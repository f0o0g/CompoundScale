"""Offline backup CLI. Every invocation, including its working directory, is isolated."""
from hashlib import sha256
import errno
import json
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

from collector import backup as tool


PROJECT = Path(__file__).resolve().parents[1]
RELEASE = "0123456789abcdef01234567"
SECRET = "TEST-ONLY-DO-NOT-LOG"


def write_json(path, data):
    path.write_bytes(json.dumps(data, ensure_ascii=False).encode("utf-8"))


def make_batch(folder, label="test"):
    folder.mkdir(parents=True)
    batch = folder / "batch.json"
    write_json(batch, {"securities": [], "label": label})
    write_json(folder / "manifest.json", {"complete": True, "files": [
        {"path": batch.name, "sha256": sha256(batch.read_bytes()).hexdigest()}
    ]})


class BackupCli(unittest.TestCase):
    def setUp(self):
        tmp = TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve()
        self.home = self.root / "原 实例"
        self.backup = self.root / "备份 01"
        self.target = self.root / "离线 副本"
        self.private = self.home / "private"
        self.private.mkdir(parents=True)
        (self.private / "owner.key").write_text(SECRET, encoding="utf-8")
        self.release = self.home / "releases" / (RELEASE + ".json")
        self.release.parent.mkdir()
        self.batch = self.home / "batches" / "e"
        make_batch(self.batch)
        self.publish(self.batch)

    def publish(self, folder, **extra):
        header = {"source": str(folder), "updated_at": "2026-12-25 19:00:00"}
        write_json(self.home / "current.json", dict(header, id=RELEASE))
        write_json(self.release, dict(header, batch={"securities": []}, **extra))

    def cli(self, action, *extra, output=None, target=None, fails=False, **environment):
        args = [sys.executable, "-X", "utf8", "-m", "collector.backup", action]
        if action in ("plan", "create"):
            args += ["--home", self.home, "--output", output or self.backup]
        else:
            args += ["--backup", self.backup]
            if action == "restore":
                args += ["--target", target or self.target]
        env = {k: v for k, v in os.environ.items() if not k.startswith("CS_")}
        env.update(PYTHONPATH=str(PROJECT), PYTHONDONTWRITEBYTECODE="1", **environment)
        result = subprocess.run([*args, *extra], cwd=self.root, env=env, capture_output=True,
                                encoding="utf-8", timeout=20)
        log = result.stdout + result.stderr
        self.assertNotIn(SECRET, log)
        self.assertNotIn("Traceback", log)
        if fails:
            self.assertNotEqual(result.returncode, 0, log)
            self.assertRegex(log, "[一-鿿]")
            return log
        self.assertEqual(result.returncode, 0, log)
        return json.loads(result.stdout)

    def test_round_trip_without_original_directory(self):
        self.cli("plan")
        self.assertFalse(self.backup.exists())
        self.cli("create")
        self.assertTrue((self.backup / "manifest.sha256").is_file())
        self.assertNotIn(SECRET, (self.backup / "manifest.json").read_text(encoding="utf-8"))
        self.assertFalse((self.backup / "instance" / ".instance.lock").exists())
        self.home.rename(self.root / "unavailable")
        self.cli("verify")
        self.cli("restore")
        self.assertTrue((self.target / ".restore-offline.json").is_file())
        self.assertEqual((self.target / "private" / "owner.key").read_text(encoding="utf-8"), SECRET)
        for name in ("current.json", "releases/" + self.release.name):
            source = json.loads((self.target / name).read_bytes())["source"]
            self.assertEqual(Path(source).resolve(), self.target / "batches" / "e")
        self.cli("verify")

    def test_legacy_summary_is_verified_without_rewriting_the_seal(self):
        self.cli("create")
        path = self.backup / "manifest.json"
        meta = json.loads(path.read_bytes())
        self.assertEqual(meta["version"], "1.7.0")
        new_fields = ("decisions", "tracked_valuations", "pending_reviews")
        for key in new_fields:
            del meta["summary"][key]

        def seal():
            raw = tool.encode(meta)
            path.write_bytes(raw)
            (self.backup / "manifest.sha256").write_bytes((sha256(raw).hexdigest() + "\n").encode())
            return raw

        seal()
        self.assertIn("对照不一致", self.cli("verify", fails=True))
        meta["version"] = "1.6.0"
        original = seal()
        result = self.cli("verify")
        for key in new_fields:
            self.assertEqual(result["summary"][key], 0)
        restored = self.cli("restore")
        self.assertEqual(restored["original"], restored["restored"])
        self.assertEqual(path.read_bytes(), original)
        meta["summary"]["watch"] = 1
        seal()
        self.assertIn("对照不一致", self.cli("verify", fails=True))

    def linked_records(self):
        basis = dict(code="600900", date="2025-10-31", listed="2003-11-18", period="2025-09-30",
                     share_class="A", target_year=2025, target_date="2026-10-31")
        forecast = dict(basis, id="f1", release_id=RELEASE, snapshot_id="s1", review_id="r1", review_hash="hash")
        price = dict(forecast, id="v1", forecast_id="f1", prices={"target_date": basis["target_date"]},
                     valuation={"target_price": 25, "buy_limit": None})
        change = dict(id="c1", release_id=RELEASE, source=SECRET, impact=True, invalid=False)
        track = dict(basis, forecast_id="f1", valuation_id="v1", release_id=RELEASE, _basis=basis,
                     pending=True, invalid=False, active=[], changes=[change])
        alert = dict(code="600900", forecast_id="f1", valuation_id="v1", release_id=RELEASE, read=True,
                     kind="fiscal_pending", change_ids=["c1"])
        group = dict(current="v1", tracks={"v1": track}, actions=[dict(action="bind", valuation_id="v1")])
        watch = dict(items=[dict(code="600900")], alerts=[alert], tracking={"600900": group})
        decision = dict(id="d1", forecast_id="f1", valuation_id="v1", code="600900", release_id=RELEASE,
                        valuation=dict(price, **price["valuation"]), action="buy", transaction_id="t1", run_id="",
                        transaction=dict(id="t1", code="600900", kind="buy"), reason=SECRET)
        trial = dict(forecast, id="f2", tracking=dict(valuation_id="v1", checked=True, revision=2, change_ids=["c1"]))
        research = dict(fiscal_versions=[forecast, trial], fiscal_valuations=[price], decisions=[decision])
        return research, watch

    def write_linked(self, research, watch):
        write_json(self.private / "research.json", research)
        write_json(self.private / "portfolio-watch.json", dict(revision=3, data=watch))

    def test_tracking_and_decisions_round_trip_with_read_alert(self):
        research, watch = self.linked_records()
        self.write_linked(research, watch)
        result = self.cli("create")
        self.assertNotIn(SECRET, (self.backup / "manifest.json").read_text(encoding="utf-8"))
        self.home.rename(self.root / "disconnected")
        report = self.cli("restore")
        self.assertEqual(result["summary"], report["original"])
        self.assertEqual(result["summary"], report["restored"])
        for key in ("decisions", "tracked_valuations", "pending_reviews"):
            self.assertEqual(report["restored"][key], 1)
        self.assertEqual(report["restored"]["unread"], 0)
        self.assertEqual(json.loads((self.target / "private/research.json").read_bytes()), research)
        self.assertEqual(json.loads((self.target / "private/portfolio-watch.json").read_bytes())["data"], watch)

    def test_unbound_tracking_preserves_historical_links_without_counting_them(self):
        research, watch = self.linked_records()
        group = watch["tracking"]["600900"]
        group["current"] = ""
        group["actions"].append(dict(action="unbind", valuation_id="v1"))
        watch["items"] = []
        self.write_linked(research, watch)
        summary = self.cli("create")["summary"]
        self.assertEqual(summary["decisions"], 1)
        self.assertEqual(summary["tracked_valuations"], 0)
        self.assertEqual(summary["pending_reviews"], 0)
        # A decision retains the original trade even after a ledger deletion.
        self.assertEqual(summary["transactions"], 0)

    def test_only_recorded_review_can_clear_pending_changes(self):
        research, watch = self.linked_records()
        group = watch["tracking"]["600900"]
        track = group["tracks"]["v1"]
        track["pending"] = False
        self.write_linked(research, watch)
        self.assertIn("暂停", self.cli("create", fails=True))
        group["actions"].append(dict(action="confirm", valuation_id="v1", reason=SECRET,
                                     release_id=RELEASE, change_count=1))
        self.write_linked(research, watch)
        self.assertEqual(self.cli("create", output=self.root / "confirmed")["summary"]["pending_reviews"], 0)
        track["changes"].append(dict(id="c2", impact=True, invalid=True, release_id=RELEASE))
        self.write_linked(research, watch)
        self.assertIn("失效", self.cli("create", fails=True))
        track.update(pending=True, invalid=True)
        self.write_linked(research, watch)
        self.assertEqual(self.cli("create")["summary"]["pending_reviews"], 1)

    def test_broken_business_links_prevent_backup(self):
        for message, corrupt in [
            ("跟踪版本", lambda s, w: w["tracking"]["600900"].update(current="missing")),
            ("估值跟踪", lambda s, w: w["tracking"]["600900"]["tracks"]["v1"].update(forecast_id="f2")),
            ("暂停", lambda s, w: w["tracking"]["600900"]["tracks"]["v1"].update(active=["buy"])),
            ("估值变化", lambda s, w: w["alerts"][0].update(change_ids=["missing"])),
            ("估值变化", lambda s, w: s["fiscal_versions"][1]["tracking"].update(change_ids=["missing"])),
            ("私人决策", lambda s, w: s["decisions"][0].update(valuation_id="missing")),
            ("流水快照", lambda s, w: s["decisions"][0]["transaction"].update(code="601600")),
        ]:
            with self.subTest(message=message):
                research, watch = self.linked_records()
                corrupt(research, watch)
                self.write_linked(research, watch)
                self.assertIn(message, self.cli("create", fails=True))
                self.assertFalse(self.backup.exists())

    def test_existing_backup_and_target_are_never_replaced(self):
        self.cli("create")
        manifest = (self.backup / "manifest.json").read_bytes()
        (self.private / "owner.key").write_bytes(b"changed-after-backup")
        self.cli("create", fails=True)
        self.assertEqual((self.backup / "manifest.json").read_bytes(), manifest)
        self.cli("verify")
        self.target.mkdir()
        marker = self.target / "important"
        marker.write_bytes(b"unchanged")
        self.cli("restore", fails=True)
        self.assertEqual(list(self.target.iterdir()), [marker])
        self.assertEqual(marker.read_bytes(), b"unchanged")

    def test_refuses_overlapping_and_nested_paths(self):
        nested = self.home / "nested"
        self.cli("create", output=nested, fails=True)
        self.assertFalse(nested.exists())
        self.cli("create")
        self.cli("restore", target=self.backup / "nested", fails=True)
        self.cli("restore", target=self.home, fails=True)
        self.cli("verify")
        self.assertTrue(self.release.is_file())

    def test_lock_contention_then_release(self):
        with (self.home / ".instance.lock").open("a+b") as lock:
            if os.name == "nt":
                import msvcrt
                msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
            else:
                import fcntl
                fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            self.cli("create", fails=True)
            self.assertFalse(self.backup.exists())
        self.cli("create")
        self.cli("verify")

    def test_tamper_and_unlisted_file_block_restore(self):
        self.cli("create")
        payload = self.backup / "instance"
        for path in (payload / "private" / "owner.key", payload / "extra",
                     self.backup / "manifest.json"):
            with self.subTest(path=path.name):
                original = path.read_bytes() if path.exists() else None
                path.write_bytes(b"!" + original[1:] if original else b"unexpected")
                self.cli("verify", fails=True)
                self.cli("restore", fails=True)
                self.assertFalse(self.target.exists())
                if original is None:
                    path.unlink()
                else:
                    path.write_bytes(original)
        self.cli("verify")

    def test_external_batch_is_opt_in_and_manifest_only(self):
        external = self.root / "授权 批次"
        make_batch(external, "external-only")
        (external / "unrelated.txt").write_text(SECRET, encoding="utf-8")
        self.publish(external)
        omitted = self.root / "no-permission"
        result = self.cli("create", output=omitted)
        self.assertEqual(len(result["omitted"]), 2)
        self.assertFalse(any(b"external-only" in p.read_bytes() for p in omitted.rglob("batch.json")))
        trial = self.root / "unavailable-batch"
        with patch.dict(os.environ, CS_DATABASE_URL=""):
            tool.restore(omitted, trial)
        mapped = Path(json.loads((trial / "current.json").read_bytes())["source"])
        self.assertIn(trial, mapped.parents)
        self.assertFalse(mapped.exists())
        self.cli("create", "--include-batch", external)
        self.assertFalse(list(self.backup.rglob("unrelated.txt")))
        external.rename(self.root / "unavailable")
        self.cli("restore")
        path = Path(json.loads((self.target / "current.json").read_bytes())["source"])
        self.assertIn(self.target, path.resolve().parents)
        self.assertEqual(json.loads((path / "batch.json").read_bytes())["label"], "external-only")

    def test_nested_history_batch_files(self):
        for external in (False, True):
            with self.subTest(external=external):
                batch = self.batch
                if external:
                    batch = self.root / "approved"
                    make_batch(batch)
                data = batch / "prices" / "2025" / "600900.json"
                data.parent.mkdir(parents=True)
                data.write_bytes(b"[]")
                index = batch / "manifest.json"
                manifest = json.loads(index.read_bytes())
                manifest["files"].append({"path": "prices/2025/600900.json",
                                          "sha256": sha256(data.read_bytes()).hexdigest()})
                write_json(index, manifest)
                self.publish(batch)
                args = ["--include-batch", batch] if external else []
                self.cli("create", *args, output=self.root / f"nested-{external}")
                data.write_bytes(b"[1]")
                self.cli("create", *args, fails=True)
                self.assertFalse(self.backup.exists())

    def test_incomplete_fiscal_state_is_not_a_valid_backup(self):
        write_json(self.private / "research.json", {"fiscal_valuations": [{"forecast_id": "missing"}]})
        self.cli("create", fails=True)
        self.assertFalse(self.backup.exists())

    def test_fiscal_price_must_link_to_confirmed_snapshot(self):
        entry = dict(id="version1", code="600900", release_id=RELEASE, snapshot_id="s1",
                     review_id="r1", review_hash="confirmed")
        price = dict(entry, forecast_id=entry["id"], snapshot_id="s2")
        write_json(self.private / "research.json", {"fiscal_versions": [entry], "fiscal_valuations": [price]})
        self.assertIn("依据不一致", self.cli("create", fails=True))
        self.assertFalse(self.backup.exists())

    def test_saved_screen_and_plan_require_archived_release(self):
        missing = "f" * 24
        path = self.private / "valuations" / "600900.json"
        path.parent.mkdir()
        write_json(path, [{"release_id": missing, "code": "600900"}])
        self.assertIn("估值方案缺少", self.cli("create", fails=True))
        write_json(path, [{"release_id": RELEASE, "code": "600900"}])
        saved = self.private / "screens" / (RELEASE + ".jsonl")
        saved.parent.mkdir()
        header = {"id": saved.stem, "count": 1, "release_id": missing}
        details = {"codes": ["600900"], "rows": [{"code": "600901"}]}
        for issue in ("缺少对应", "结果与摘要不一致"):
            saved.write_text(json.dumps(header) + "\n" + json.dumps(details), encoding="utf-8")
            self.assertIn(issue, self.cli("create", fails=True))
            header["release_id"] = RELEASE
        self.assertFalse(self.backup.exists())

    def test_failure_injection_preserves_previous_backup(self):
        self.cli("create")
        output = self.root / "next"
        with patch.dict(os.environ, CS_DATABASE_URL=""):
            with patch.object(tool.shutil, "disk_usage") as capacity:
                capacity.return_value.free = 0
                with self.assertRaisesRegex(tool.BackupError, "空间不足"):
                    tool.create(self.home, output)
            for failure in (KeyboardInterrupt(), OSError(errno.ENOSPC, "test")):
                with patch.object(tool, "write", side_effect=failure):
                    with self.assertRaises(type(failure)):
                        tool.create(self.home, output)
                self.assertFalse(output.exists())
                self.assertFalse(list(self.root.glob(".cs-partial-*")))
            with patch.object(tool, "write", side_effect=KeyboardInterrupt()):
                with self.assertRaises(KeyboardInterrupt):
                    tool.restore(self.backup, self.target)
            self.assertFalse(self.target.exists())
        self.cli("verify")

    def test_uncoordinated_write_cancels_publication(self):
        copy = tool.copy_tree

        def concurrent_write(*args):
            files = copy(*args)
            (self.home / "history-job.json").write_bytes(b"{}")
            return files

        with patch.dict(os.environ, CS_DATABASE_URL=""), patch.object(tool, "copy_tree", concurrent_write):
            with self.assertRaisesRegex(tool.BackupError, "发生变化"):
                tool.create(self.home, self.backup)
        self.assertFalse(self.backup.exists())
        self.assertFalse(list(self.root.glob(".cs-partial-*")))

    def test_external_manifest_cannot_include_siblings(self):
        external = self.root / "external"
        make_batch(external)
        sibling = self.root / "sibling.txt"
        sibling.write_bytes(SECRET.encode())
        file = external / "manifest.json"
        manifest = json.loads(file.read_bytes())
        manifest["files"].append({"path": "../sibling.txt", "sha256": sha256(sibling.read_bytes()).hexdigest()})
        write_json(file, manifest)
        self.publish(external)
        self.cli("create", "--include-batch", external, fails=True)
        self.assertFalse(self.backup.exists())

    def test_required_market_part_cannot_be_missing_or_changed(self):
        digest = sha256(b"{}").hexdigest()
        self.publish(self.batch, layout="market-parts-v1", records={"6009": digest}, quotes={})
        self.cli("create", fails=True)
        part = self.release.parent / "parts" / (digest + ".json")
        part.parent.mkdir()
        part.write_bytes(b"[]")
        self.cli("create", fails=True)
        part.write_bytes(b"{}")
        self.cli("create")
        (self.backup / "instance" / "releases" / "parts" / part.name).unlink()
        self.cli("restore", fails=True)
        self.assertFalse(self.target.exists())

    def test_research_requires_both_original_and_extracted_parts(self):
        key = "doc-" + "a" * 64
        original = self.private / (key + ".txt")
        parts = self.private / (key + ".parts.json")
        doc = {"id": key, "file": original.name, "filename": "报告.txt",
               "sha256": sha256(SECRET.encode()).hexdigest(), "parts_hash": sha256(b"[]").hexdigest()}
        write_json(self.private / "research.json", {"documents": [doc]})
        self.cli("create", fails=True)
        original.write_bytes(SECRET.encode())
        self.cli("create", fails=True)
        parts.write_bytes(b"[]")
        write_json(self.private / "research.json", {"documents": [dict(doc, parts_hash=None)]})
        self.assertIn("摘要", self.cli("create", fails=True))
        write_json(self.private / "research.json", {"documents": [doc]})
        self.cli("create")
        self.cli("verify")

    def test_refuses_database_mode_without_logging_connection(self):
        self.cli("create", fails=True, CS_DATABASE_URL="postgresql://owner:" + SECRET + "@localhost/test")
        self.assertFalse(self.backup.exists())


if __name__ == "__main__":
    unittest.main()
