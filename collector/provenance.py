"""Carry checked disclosures and their immutable source documents across releases."""
from datetime import datetime
import json
import re

from .__main__ import digest


def publication(value):
    """Match C++ publication_key; do not turn a date into a midnight disclosure."""
    if not isinstance(value, str) or not re.fullmatch(
            r"[0-9]{4}-[0-9]{2}-[0-9]{2}(?:[ T][0-9]{2}:[0-9]{2}(?::[0-9]{2})?)?", value):
        raise ValueError("披露日期或北京时间无效")
    stamp = datetime.fromisoformat(value)
    return value if len(value) == 10 else stamp.isoformat(sep=" ", timespec="seconds")


def protect_verified(before, fresh, key):
    """A repeated vendor snapshot cannot supersede a manually checked notice.

    A vendor's later, independently dated notice must still be visible. Its
    amount is not verified by the preceding notice or the preceding review.
    """
    checked = {}
    for row in before:
        if row.get("verified"):
            checked[row[key]] = max(checked.get(row[key], ""), row["pub"][:10])
    return [r for r in fresh if r.get("verified") or r["pub"][:10] > checked.get(r[key], "")]


def write_original(folder, index, raw, checksum):
    if not raw or digest(raw) != checksum:
        raise ValueError("证据原件为空或 SHA-256 校验不一致")
    name = f"evidence-{checksum}.bin"
    if name not in index:
        path = folder / name
        if path.exists():
            if path.is_symlink() or digest(path.read_bytes()) != checksum:
                raise ValueError("输出目录存在冲突的原件")
        else:
            with path.open("xb") as f:
                f.write(raw)
        index[name] = checksum
    return name


def inherit_originals(previous, folder, index):
    """Never drop archived PDFs when a later history or daily refresh wins."""
    if not index:
        return
    if not previous or not isinstance(index, dict):
        raise ValueError("保留核验原件需要上次发布目录")
    manifest = json.loads((previous / "manifest.json").read_bytes())
    known = {f["path"]: f["sha256"] for f in manifest["files"]}
    copied = {}
    for name, sha in index.items():
        path = previous / name
        if (not manifest.get("complete") or not re.fullmatch(r"[a-f0-9]{64}", sha)
                or name != f"evidence-{sha}.bin" or known.get(name) != sha
                or path.resolve().parent != previous.resolve()):
            raise ValueError("核验原件不在上次发布清单内")
        write_original(folder, copied, path.read_bytes(), sha)


def original_files(index):
    return [dict(path=name, sha256=sha) for name, sha in sorted(index.items())]
