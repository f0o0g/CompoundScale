"""CompoundScale 1.7 local file-store backup and isolated restore.

Run from the project root with python -X utf8 -m collector.backup --help.
The backup directory is private and contains credentials. It is not encrypted.
"""
import argparse
import errno
import hashlib
import json
import os
import shutil
import stat
import sys
import tempfile
from contextlib import contextmanager
from datetime import datetime, timezone
from pathlib import Path

from .backup_checks import BackupError, batch_files, headers, inspect_instance, parse, require, safe_name

FORMAT = "compoundscale-file-v1"
VERSION = "1.7.0"
LOCK = ".instance.lock"
OFFLINE = ".restore-offline.json"
MANIFEST = "manifest.json"
SEAL = "manifest.sha256"


def stamp():
    return datetime.now(timezone.utc).isoformat(timespec="seconds")


def encode(data):
    return json.dumps(data, ensure_ascii=False, sort_keys=True, indent=2).encode("utf-8") + b"\n"


def sha(data):
    return hashlib.sha256(data).hexdigest()


def write(path, data, *, replace_staged=False):
    with path.open("wb" if replace_staged else "xb") as f:
        f.write(data)
        f.flush()
        os.fsync(f.fileno())


def check_type(path):
    info = path.lstat()
    require((stat.S_ISDIR(info.st_mode) or stat.S_ISREG(info.st_mode))
            and not getattr(info, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT,
            f"不支持链接、重解析点或特殊文件 {path.name}")
    return info


@contextmanager
def instance_lock(home):
    # The running service holds the same kernel lock, including during startup.
    path = home / LOCK
    if os.path.lexists(path):
        check_type(path)
    fd = os.open(path, os.O_RDWR | os.O_CREAT | getattr(os, "O_NOFOLLOW", 0), 0o600)
    try:
        try:
            if os.name == "nt":
                import msvcrt
                msvcrt.locking(fd, msvcrt.LK_NBLCK, 1)
            else:
                import fcntl
                fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError:
            raise BackupError("实例正在运行或备份中，先停止服务再重试") from None
        yield
    finally:
        os.close(fd)


def inventory(home, *, live=False):
    """Index real directory entries. Do not construct file paths from a backup manifest."""
    items, dirs = {}, []

    def visit(folder):
        for path in sorted(folder.iterdir()):
            name = safe_name(path.relative_to(home).as_posix())
            info = check_type(path)
            if live and name == LOCK:
                continue
            if stat.S_ISDIR(info.st_mode):
                dirs.append(name)
                visit(path)
            else:
                items[name] = path

    check_type(home)
    visit(home)
    return items, sorted(dirs)


def signature(items):
    result = {}
    for name, path in items.items():
        info = check_type(path)
        result[name] = (info.st_size, info.st_mtime_ns, info.st_ino)
    return result


def transfer(src, dest=None):
    digest = hashlib.sha256()
    size = 0
    with src.open("rb") as reader:
        writer = dest.open("xb") if dest else None
        try:
            while chunk := reader.read(1024 * 1024):
                digest.update(chunk)
                size += len(chunk)
                if writer:
                    writer.write(chunk)
            if writer:
                writer.flush()
                os.fsync(writer.fileno())
        finally:
            if writer:
                writer.close()
    return {"sha256": digest.hexdigest(), "size": size}


def compare_names(expected, actual):
    for name in sorted(set(expected) ^ set(actual)):
        if name not in actual:
            raise BackupError(f"备份缺少文件或目录 {name}")
        raise BackupError(f"备份含未登记文件或目录 {name}")


def copy_tree(items, dirs, target, expected=None):
    for name in dirs:
        (target / name).mkdir(mode=0o700)
    files = {}
    for name, path in items.items():
        check_type(path)
        files[name] = transfer(path, target / name)
        if expected is not None:
            require(files[name] == expected[name], f"复制时文件已改变 {name}")
    return files


def checked_files(root, manifest):
    items, dirs = inventory(root)
    expected = manifest["files"]
    for name in [*expected, *manifest["directories"]]:
        safe_name(name)
    compare_names(expected, items)
    compare_names(manifest["directories"], dirs)
    for name, path in items.items():
        require(transfer(path) == expected[name], f"备份文件校验失败 {name}")
    summary = inspect_instance(root, expected, manifest["sources"])
    require(summary == manifest["summary"], "备份业务记录对照不一致")
    return items, dirs


def bundle(home, allowed):
    """Map batch pointers to portable relative names. Outside files need explicit opt-in."""
    items, dirs = inventory(home, live=True)
    sources, omitted, added = {}, [], {}
    approved = {p.resolve(strict=True) for p in allowed}
    for name in headers(items):
        raw = parse(items[name], name)["source"]
        require(isinstance(raw, str) and raw, f"无效的来源路径 {name}")
        # No network probes or file reads of an unapproved external reference.
        origin = Path(os.path.abspath(raw))
        rel = None
        if origin.is_relative_to(home):
            key = origin.relative_to(home).as_posix()
            if f"{key}/manifest.json" in items:
                rel = safe_name(key)
            else:
                omitted.append({"reference": name, "reason": "原始批次缺少清单，仅保留已有文件及行情快照"})
        elif origin in approved:
            if origin not in added:
                check_type(origin)
                index = origin / MANIFEST
                check_type(index)
                members = batch_files(parse(index, MANIFEST))
                key = "batches/authorized-" + sha(str(origin).encode("utf-8"))[:20]
                require(key not in dirs and key not in items, "外部批次与已有目录冲突")
                dirs.extend(["batches", key])
                for filename in [MANIFEST, *members]:
                    # Historic batches include prices/... . Check every parent
                    # before accessing a file, even for an approved batch.
                    parent = origin
                    for part in filename.split("/")[:-1]:
                        parent /= part
                        require(stat.S_ISDIR(check_type(parent).st_mode), "原始批次目录无效")
                        dirs.append(key + "/" + parent.relative_to(origin).as_posix())
                    path = origin / filename
                    require(stat.S_ISREG(check_type(path).st_mode), "批次成员必须是普通文件")
                    items[key + "/" + filename] = path
                added[origin] = key
            rel = added[origin]
        else:
            omitted.append({"reference": name, "reason": "实例外批次未授权，未打包原件"})
        sources[name] = rel
    require(approved == set(added), "指定的授权目录未被实例引用，或已包含在实例内")
    return items, sorted(set(dirs)), sources, omitted


def destination(path, root):
    require(not os.path.lexists(path), "目标已存在，请使用全新的目录，原文件不会被覆盖")
    dest = path.resolve()
    require(not dest.is_relative_to(root) and not root.is_relative_to(dest),
            "源目录与目标目录不可相互嵌套")
    for p in dest.parents:
        if (p / "current.json").is_file() or (p / SEAL).is_file():
            raise BackupError("目标不能位于其他实例或备份内")
    return dest


def space(dest, size, count):
    parent = next(p for p in dest.parents if p.exists())
    require(parent.is_dir(), "目标上级路径不是目录")
    free = shutil.disk_usage(parent).free
    # Include room for the manifest, directory entries and filesystem block padding.
    required = size + count * 8192 + 1024 * 1024
    require(free >= required, f"目标可用空间不足，预计需 {required} 字节，可用 {free} 字节")
    return {"estimated_bytes": required, "free_bytes": free}


@contextmanager
def staging(dest):
    """A failed or interrupted copy is never published under its requested name."""
    dest.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
    tmp = Path(tempfile.mkdtemp(prefix=".cs-partial-", dir=dest.parent))
    try:
        yield tmp
        require(not os.path.lexists(dest), "目标已存在，停止发布")
        tmp.rename(dest)
    except BaseException:
        shutil.rmtree(tmp, ignore_errors=True)
        raise


def verify(backup):
    require(backup.is_dir(), "备份目录不存在")
    for member in (MANIFEST, SEAL, "instance"):
        require(os.path.lexists(backup / member), f"备份未完成，缺少 {member}")
        check_type(backup / member)
    raw = (backup / MANIFEST).read_bytes()
    require((backup / SEAL).read_bytes() == (sha(raw) + "\n").encode(), "备份清单校验失败")
    manifest = json.loads(raw)
    require(manifest["format"] == FORMAT, "不支持此备份格式")
    # Only extend the verified in-memory summary. Never rewrite a sealed V1.6
    # backup or ignore a missing counter on newly created backups.
    if manifest["version"] == "1.6.0":
        for key in ("decisions", "tracked_valuations", "pending_reviews"):
            manifest["summary"].setdefault(key, 0)
    items, dirs = checked_files(backup / "instance", manifest)
    return manifest, items, dirs


def create(home, output, allowed=(), dry_run=False):
    require(not os.environ.get("CS_DATABASE_URL"), "仅支持文件模式，不能以文件备份代替 PostgreSQL 备份")
    require(home.is_dir() and (home / "current.json").is_file(), "未找到文件模式实例或 current.json")
    require(not (home.parent / SEAL).is_file(), "不可把备份内容当作运行实例")
    home = home.resolve()
    dest = destination(output, home)
    for path in allowed:
        require(not dest.is_relative_to(path.resolve()), "备份不能放在授权批次中")

    def prepare():
        items, dirs, sources, omitted = bundle(home, allowed)
        before = signature(items)
        size = sum(s[0] for s in before.values())
        info = {"home": str(home), "output": str(dest), "version": VERSION, "bytes": size,
                "file_count": len(items), "omitted": omitted, **space(dest, size, len(items))}
        if dry_run:
            return {"message": "预检通过，正式备份前请停止服务", **info}
        with staging(dest) as tmp:
            root = tmp / "instance"
            root.mkdir(mode=0o700)
            files = copy_tree(items, dirs, root)
            # Also detect legacy writers that don't participate in the instance lock.
            after, folders, refs, skipped = bundle(home, allowed)
            require(signature(after) == before and folders == dirs and refs == sources and skipped == omitted,
                    "备份期间实例发生变化，请停止所有写入并重新备份")
            summary = inspect_instance(root, files, sources)
            manifest = {"format": FORMAT, "created_utc": stamp(), "version": VERSION,
                        "directories": dirs, "files": files, "sources": sources,
                        "summary": summary, "omitted": omitted}
            data = encode(manifest)
            write(tmp / MANIFEST, data)
            write(tmp / SEAL, (sha(data) + "\n").encode())
            verify(tmp)
        return {"message": "备份与校验完成，请妥善保护含凭据的副本", "summary": summary, **info}

    if dry_run:
        return prepare()
    with instance_lock(home):
        return prepare()


def restore(backup, target):
    require(not os.environ.get("CS_DATABASE_URL"), "隔离恢复只支持文件模式，禁止连接数据库")
    backup = backup.resolve()
    dest = destination(target, backup)
    manifest, items, dirs = verify(backup)
    files = manifest["files"]
    space(dest, sum(f["size"] for f in files.values()), len(files))
    with staging(dest) as root:
        copy_tree(items, dirs, root, expected=files)
        checked_files(root, manifest)
        # Rebase only store metadata. Do not rewrite evidence, raw data or user-provided text.
        for name, rel in manifest["sources"].items():
            path = root / name
            obj = parse(path, name)
            mapped = dest / rel if rel else dest / ".unavailable" / Path(name).stem
            obj["source"] = str(mapped)
            # Old releases may contain the entire market in one compact JSON file.
            # Avoid expanding them far beyond the preflight space estimate.
            data = json.dumps(obj, ensure_ascii=False, separators=(",", ":"), allow_nan=False)
            write(path, data.encode("utf-8"), replace_staged=True)
            require(parse(path, name) == obj, f"重定位后校验失败 {name}")
        restored = inspect_instance(root, files, manifest["sources"])
        require(restored == manifest["summary"], "恢复结果与原实例记录不一致")
        report = {"created_utc": stamp(), "backup_utc": manifest["created_utc"],
                  "version": manifest["version"], "checked_files": len(items),
                  "original": manifest["summary"], "restored": restored,
                  "omitted": manifest["omitted"], "offline": True}
        marker = root / OFFLINE
        if marker.exists():
            marker.unlink()
        write(marker, encode(report))
    return {"message": "隔离恢复完成，核对通过前不要切换正式实例", "target": str(dest), **report}


def main():
    parser = argparse.ArgumentParser(description="CompoundScale V1.7 本地文件模式备份与隔离恢复")
    commands = parser.add_subparsers(dest="action", required=True)
    for action, brief in [("plan", "只读预检"), ("create", "停服备份到新目录"),
                          ("verify", "校验完整性"), ("restore", "试恢复到新目录")]:
        sub = commands.add_parser(action, help=brief)
        if action in ("plan", "create"):
            sub.add_argument("--home", type=Path, default=os.environ.get("CS_HOME") or ".var/instance")
            sub.add_argument("--output", type=Path, required=True)
            sub.add_argument("--include-batch", type=Path, action="append", default=[],
                             help="仅在有留存许可时指定实例外批次目录，可重复")
        else:
            sub.add_argument("--backup", type=Path, required=True)
        if action == "restore":
            sub.add_argument("--target", type=Path, required=True)
    args = parser.parse_args()
    try:
        if args.action in ("plan", "create"):
            result = create(args.home, args.output, args.include_batch, args.action == "plan")
        elif args.action == "restore":
            result = restore(args.backup, args.target)
        else:
            manifest, items, _ = verify(args.backup)
            result = {"message": "备份校验通过", "checked_files": len(items), "version": manifest["version"],
                      "summary": manifest["summary"], "omitted": manifest["omitted"]}
        print(encode(result).decode().rstrip())
        return 0
    except BackupError as exc:
        error = str(exc)
    except OSError as exc:
        error = {errno.ENOSPC: "磁盘空间不足", errno.EACCES: "访问被拒绝或文件正在使用",
                 errno.ENOENT: "文件或目录不存在"}.get(exc.errno, "无法读写文件，请检查目录和权限")
    except (ValueError, KeyError, AttributeError, TypeError, RecursionError, OverflowError):
        error = "清单或实例数据结构无效，请核对原始备份"
    except KeyboardInterrupt:
        error = "用户已中断，未完成的副本不可用于恢复"
    print(f"操作失败：{error}", file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(main())
