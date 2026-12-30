"""Offline adapters for V1.4. No service configuration or API key required."""
from contextlib import redirect_stderr, redirect_stdout
from copy import deepcopy
from io import StringIO
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

from collector import source_trial as trial
from collector.__main__ import digest, write_json
from collector.evidence import supplement

SAMPLES = Path(__file__).resolve().parents[1] / "samples"
EXAMPLE = SAMPLES / "source-trial" / "example.json"
TUSHARE = SAMPLES / "source-trial" / "tushare.json"
TERMS = SAMPLES / "source-trial" / "archive-terms.json"


class SourceTrial(unittest.TestCase):
    def setUp(self):
        tmp = TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.path = self.root / "vendor.json"
        self.vendor = json.loads(EXAMPLE.read_bytes())
        self.stock = self.vendor["securities"][0]
        self.options = dict(archive=True, captured_at="2025-11-01 12:00:00", terms_path=TERMS)

    def convert(self, doc):
        write_json(self.path, doc)
        return trial.convert(self.path)

    def reject(self, doc):
        with self.assertRaises((ValueError, KeyError)):
            self.convert(doc)

    def test_cli_normalizes_versions_units_and_keeps_original(self):
        output = self.root / "trial.json"
        command = ["source_trial", "--input", str(EXAMPLE), "--output", str(output)]
        with patch("sys.argv", command), redirect_stdout(StringIO()), redirect_stderr(StringIO()):
            self.assertEqual(trial.main(), 0)
            self.assertEqual(trial.main(), 1)
        result = json.loads(output.read_bytes())
        self.assertEqual(result["originals"], {EXAMPLE.name: digest(EXAMPLE.read_bytes())})
        self.assertEqual(result["units"], trial.UNITS)
        security, = result["securities"]
        self.assertEqual((security["code"], security["listed"]), ("600900", "2003-11-18"))
        self.assertEqual([r["pub"] for r in security["filings"]],
                         ["2025-10-30 19:23:00", "2025-10-31 15:00:01"])
        self.assertEqual(security["filings"][0]["profit"], 28192874494.95)
        self.assertEqual(security["filings"][1]["locator"], "/securities/0/filings/1")
        self.assertEqual(security["shares"][0]["a"], 24468217716)
        self.assertEqual(security["operations"][1]["value"], 24468217716)
        self.assertEqual(security["operations"][1]["unit"], "shares")
        self.assertEqual(security["dividends"][0]["per_ten"], 7.33)
        self.assertNotIn("cash_a", security["dividends"][0])

    def test_unknowns_are_not_converted_to_zero_or_permissions(self):
        raw = json.loads(TUSHARE.read_bytes())
        data = self.convert(raw)
        self.assertIsNone(data["terms"]["annual_cny"])
        self.assertIsNone(data["terms"]["multi_user"])
        self.assertIs(data["terms"]["export"], False)
        stock, = data["securities"]
        price, = stock["quotes"]
        self.assertEqual((price["date"], price["close"]), ("2025-10-30", 28.47))
        filing, = stock["filings"]
        self.assertIsNone(filing["equity"])
        self.assertEqual(filing["pub"], raw["captured_at"])
        self.assertIn("2025-10-30", filing["locator"])
        raw["captured_at"] = "2025-10-30 15:10:00"
        self.assertEqual(self.convert(raw)["securities"][0]["filings"][0]["pub"], "2025-10-30")

    def test_tushare_snapshot_is_never_available_before_capture_or_its_announcement(self):
        raw = json.loads(TUSHARE.read_bytes())
        daily, income = raw["securities"][0]["responses"]
        income["data"]["fields"].extend(["revenue", "n_income"])
        income["data"]["items"][0].extend([123456789, 999999])
        daily["data"]["fields"].append("vol")
        daily["data"]["items"][0].append(987)
        raw["captured_at"] = "2025-10-31 15:00:01"
        stock, = self.convert(raw)["securities"]
        self.assertEqual(stock["filings"][0]["pub"], raw["captured_at"])
        self.assertEqual(stock["filings"][0]["profit"], 28192874494.95)
        self.assertNotIn("vol", stock["quotes"][0])
        self.assertNotIn("revenue", stock["filings"][0])
        raw["captured_at"] = "2025-10-30 14:59:59"
        self.reject(raw)
        raw["captured_at"] = "2025-10-30 15:00:00"
        self.assertEqual(self.convert(raw)["securities"][0]["filings"][0]["pub"], "2025-10-30")
        row = income["data"]["items"][0]
        for ann, actual in ((None, None), ("20251029", "20251031"), ("20250901", "20251030")):
            row[2:4] = [ann, actual]
            self.reject(raw)
        row[2:4] = ["20251029", None]
        income["data"]["items"].append(deepcopy(row))
        self.reject(raw)

    def test_bad_response_and_prohibited_fields(self):
        raw = json.loads(TUSHARE.read_bytes())
        responses = raw["securities"][0]["responses"]
        for bad in ({"code": 401}, {"code": False}, {"token": "placeholder"}, {"api_name": "daily_basic"},
                    {"data": dict(responses[0]["data"], token="sensitive")},
                    {"data": dict(responses[0]["data"], has_more=True)},
                    {"data": dict(responses[0]["data"], items={})},
                    {"data": dict(responses[0]["data"], fields=["ts_code", "close", "close"])},
                    {"data": dict(responses[0]["data"], items=[["600010.SH", "20251030", 28.4]])},
                    {"data": {"fields": ["ts_code"], "items": [["600010.SH"]]}},
                    {"data": {"fields": ["ts_code", "close"], "items": [["600900.SH"]]}}):
            original = responses[0]
            responses[0] = dict(original, **bad)
            self.reject(raw)
            responses[0] = original
        responses[1]["data"]["items"][0][-2] = "2"
        self.reject(raw)

    def test_time_limits_and_record_keys(self):
        for bad in ("2025-10-31 15:00", "2025-10-31 14:59:59", "2025-10-31 15:00:00"):
            self.reject(dict(self.vendor, captured_at=bad))
        self.convert(dict(self.vendor, captured_at="2025-10-31 15:00:01"))
        first = self.stock["filings"][0]
        quote = self.stock["quotes"][0]
        for bad in (dict(quotes=[quote, quote]), dict(quotes=[dict(quote, pub="20251031")]),
                    dict(quotes=[dict(quote, fx_time="2025-11-01 12:00:01")]),
                    dict(quotes=[dict(quote, h_time="20251102")]),
                    dict(filings=[first, dict(first, pub="2025-10-30 19:23:00")]),
                    dict(filings=[dict(first, period="20250929")]),
                    dict(filings=[dict(first, pub="20250929")]),
                    dict(roster=[dict(date="20251102", member=True)]),
                    dict(roster=[dict(date="20251030", member=1)]),
                    dict(shares=[dict(date="20251030", pub="20251029", total=1, a=2)]),
                    dict(operations=[dict(self.stock["operations"][0], pub="20251102")]),
                    dict(delisted=self.stock["listed"]), dict(dividends={}), dict(filings={}),
                    dict(shares=[dict(date="20251030", pub="20251102", total=1)])):
            self.reject(dict(self.vendor, securities=[dict(self.stock, **bad)]))
        # An advance notice is not today's effective share count or dividend.
        self.stock["shares"][0]["date"] = "20251103"
        self.stock["dividends"][0].update(ex="20251103", pub="20251031")
        self.stock["quotes"][0].update(h_time=None, fx_time=None)
        stock, = self.convert(self.vendor)["securities"]
        self.assertEqual(stock["dividends"][0]["pub"], "2025-10-31")
        self.assertEqual(stock["shares"][0]["date"], "2025-11-03")

    def test_conversion_preserves_units_and_refuses_rounding_shares(self):
        self.vendor["units"].update(amount="亿元", shares="亿股")
        self.stock["shares"] = [dict(date="20251030", pub="20251029", total=1.12345678)]
        self.stock["filings"][0]["profit"] = -1.011
        self.stock["filings"][1].update(cancelled=True, profit=None, equity=None)
        self.stock["dividends"][0].update(dps_a=0.733, cash_a=0.733, base_a=1, record_a=1.5, buyback_a=0.5)
        stock, = self.convert(self.vendor)["securities"]
        self.assertEqual(stock["shares"][0]["total"], 112345678)
        self.assertEqual(stock["filings"][0]["profit"], -101100000)
        self.assertTrue(stock["filings"][1]["cancelled"])
        self.assertIsNone(stock["filings"][1]["profit"])
        event, = stock["dividends"]
        self.assertEqual((event["cash_a"], event["dps_a"], event["per_ten"]), (73300000, 0.733, 7.33))
        self.assertEqual((event["base_a"], event["buyback_a"]), (100000000, 50000000))
        payload = self.path.read_text(encoding="utf-8")
        for value in ("1.1234567800000000001", "1e500", "NaN", "Infinity", "0e-999999999999999999999999"):
            self.path.write_text(payload.replace("1.12345678", value), encoding="utf-8")
            with self.assertRaises(ValueError):
                trial.convert(self.path)

    def test_reject_unknown_units_no_authorization_and_bad_records(self):
        terms = self.vendor["terms"]
        units = self.vendor["units"]
        for bad in (dict(terms, personal=False), dict(terms, retention=None),
                    dict(terms, personal=1), dict(terms, annual_cny=-1), dict(terms, reference=" ")):
            self.reject(dict(self.vendor, terms=bad))
        for bad in (dict(units, amount="USD"), dict(units, price="CNY"), dict(units, fx="HKD/CNY")):
            self.reject(dict(self.vendor, units=bad))
        for change in (dict(code="000001.SZ"), dict(listed="2025-02-29"), dict(shares=[dict(
                date="20250101", pub="20250101", a=0.00001)]), dict(quotes=[dict(date="20250101", close=0)]),
                dict(quotes=[dict(date="20250101", close=1, pe=10)])):
            self.reject(dict(self.vendor, securities=[dict(self.stock, **change)]))
        self.reject(dict(self.vendor, securities=[self.stock, deepcopy(self.stock)]))
        self.path.write_bytes(b'{"a":1,"a":2}')
        with self.assertRaisesRegex(ValueError, "字段重复"):
            trial.convert(self.path)

    def test_manual_attachment_requires_hash_and_safe_path(self):
        notice = self.root / "notice.txt"
        notice.write_bytes(b"synthetic")
        first = self.stock["filings"][0]
        first.update(verified=True, source="https://example.invalid/notice", locator="第 2 页")
        self.reject(self.vendor)
        first.update(raw_path=notice.name, raw_sha256=digest(notice.read_bytes()))
        result = self.convert(self.vendor)
        self.assertEqual(result["originals"][notice.name], first["raw_sha256"])
        self.assertEqual(result["securities"][0]["filings"][0]["raw_sha256"], first["raw_sha256"])
        self.assertTrue(result["securities"][0]["filings"][0]["verified"])
        notice.write_bytes(b"modified")
        self.reject(self.vendor)
        first.update(raw_path="../notice.txt")
        self.reject(self.vendor)

    def test_dividend_values_must_agree_after_unit_conversion(self):
        event = self.stock["dividends"][0]
        event.update(dps_a=0.733, cash_a=1.466, base_a=2)
        stock, = self.convert(self.vendor)["securities"]
        self.assertEqual(stock["dividends"][0]["cash_a"], 14660)
        for change in (dict(dps_a=7.33), dict(per_ten=0.733), dict(cash_a=14.66),
                       dict(dps_a=None, base_a=1), dict(per_ten=None, cash_a=1.47)):
            with self.subTest(change=change):
                altered = dict(self.stock, dividends=[dict(event, **change)])
                self.reject(dict(self.vendor, securities=[altered]))

    def test_sensitive_data_is_not_forwarded_or_echoed_on_failure(self):
        self.stock["filings"][0]["source"] = "https://example.invalid/?token=placeholder"
        write_json(self.path, self.vendor)
        output = self.root / "trial.json"
        command = ["source_trial", "--input", str(self.path), "--output", str(output)]
        with patch("sys.argv", command), redirect_stderr(StringIO()) as err:
            self.assertEqual(trial.main(), 1)
            self.assertNotIn("placeholder", err.getvalue())
        self.assertFalse(output.exists())

    def test_dividend_reviews_need_originals_and_explicit_zero(self):
        review = dict(since="20250719", until="20251030", ids=[], pub="20251031", zero=True)
        self.stock["dividend_reviews"] = [review]
        self.reject(self.vendor)
        notice = self.root / "notice.txt"
        notice.write_bytes(b"synthetic")
        review.update(raw_path=notice.name, raw_sha256=digest(notice.read_bytes()), locator="第 2 页", verified=True)
        stock, = self.convert(self.vendor)["securities"]
        self.assertEqual(stock["dividend_reviews"][0]["raw_sha256"], review["raw_sha256"])
        for bad in (dict(zero=False), dict(zero=1), dict(pub="20251029"), dict(until="20251102"),
                    dict(ids=["a", "a"], zero=False)):
            self.stock["dividend_reviews"] = [dict(review, **bad)]
            self.reject(self.vendor)

    def test_status_and_policy_with_missing_fields_and_invalid_price_basis(self):
        quote = self.stock["quotes"][0]
        quote.update(close=None, status="suspended")
        policy = self.stock["operations"][0]
        policy.update(field="dividend_policy", unit="原文", value="年度方案尚未确定")
        self.stock["filings"] = []
        stock, = self.convert(self.vendor)["securities"]
        self.assertEqual([q["status"] for q in stock["quotes"]], ["suspended", "priced"])
        self.assertIsNone(stock["quotes"][0]["close"])
        self.assertEqual(stock["operations"][0]["value"], policy["value"])
        self.assertFalse(stock["filings"])
        for invalid in (dict(close=1), dict(currency="USD"), dict(adjusted=True)):
            self.reject(dict(self.vendor, securities=[dict(self.stock, quotes=[dict(quote, **invalid)])]))
        policy["value"] = 0.5
        self.reject(self.vendor)
        raw = json.loads(TUSHARE.read_bytes())
        daily = raw["securities"][0]["responses"][0]["data"]
        daily["fields"].append("adjusted")
        daily["items"][0].append(True)
        self.reject(raw)

    def test_free_batch_subset_preserves_original_and_no_implicit_coverage(self):
        archive = SAMPLES / "real"
        options = dict(self.options, codes=["600900"])
        trial_doc = trial.convert(archive, **options, dates=["20251030"])
        security, = trial_doc["securities"]
        self.assertEqual([q["date"] for q in security["quotes"]], ["2025-10-30"])
        self.assertEqual(len(security["filings"]), 5)
        self.assertNotIn("dividend_since", security)
        self.assertFalse(security["roster"])
        self.assertIsNone(trial_doc["terms"]["cloud"])
        with self.assertRaisesRegex(ValueError, "未找到"):
            trial.convert(archive, **self.options, codes=["600001"])
        (self.root / "manifest.json").write_bytes((archive / "manifest.json").read_bytes())
        (self.root / "batch.json").write_bytes((archive / "batch.json").read_bytes() + b" ")
        with self.assertRaisesRegex(ValueError, "校验"):
            trial.convert(self.root, **options)

    def test_archive_permissions_must_be_explicit_and_no_new_file_in_release(self):
        archive = SAMPLES / "real"
        for args in (dict(terms_path=None), dict(captured_at="2025-10-31 14:59:59")):
            with self.assertRaises(ValueError):
                trial.convert(archive, **dict(self.options, **args))
        write_json(self.path, dict(personal=True, retention=True, reference="合成测试"))
        options = dict(self.options, terms_path=self.path)
        result = trial.convert(archive, **options)
        self.assertIsNone(result["terms"]["export"])
        self.assertIsNone(result["terms"]["annual_cny"])
        write_json(self.path, dict(personal=True, retention=False, reference="合成测试"))
        with self.assertRaisesRegex(ValueError, "授权"):
            trial.convert(archive, **options)
        output = self.root / "trial.json"
        command = ["source_trial", "--batch", str(self.root), "--terms", str(TERMS),
                   "--captured-at", options["captured_at"], "--output", str(output)]
        with patch("sys.argv", command), redirect_stderr(StringIO()) as err:
            self.assertEqual(trial.main(), 1)
            self.assertIn("目录之外", err.getvalue())
        self.assertFalse(output.exists())

    def test_v13_attachments_and_manifest_must_still_agree(self):
        notice = self.root / "notice.txt"
        notice.write_bytes(b"synthetic period review")
        checksum = digest(notice.read_bytes())
        review = dict(since="2025-07-19", until="2025-10-30", ids=[], zero=True, pub="2025-10-31",
                      source="https://example.invalid/review", raw_path=notice.name, raw_sha256=checksum, locator="第 1 页")
        stock = dict(code="600900", listed="2003-11-18", dividend_reviews=[review])
        write_json(self.path, dict(reviewed=True, units=dict(amount="CNY", shares="shares"), securities=[stock]))
        archive = self.root / "archive"
        supplement(SAMPLES / "real", archive, self.path)
        doc = trial.convert(archive, **self.options)
        attachment = f"evidence-{checksum}.bin"
        self.assertEqual(doc["originals"][attachment], checksum)
        self.assertEqual(doc["securities"][0]["dividend_reviews"][0]["raw_sha256"], checksum)
        manifest = archive / "manifest.json"
        self.assertEqual(doc["originals"][manifest.name], digest(manifest.read_bytes()))
        (archive / attachment).write_bytes(b"modified")
        with self.assertRaisesRegex(ValueError, "哈希"):
            trial.convert(archive, **self.options)
        (archive / attachment).write_bytes(notice.read_bytes())
        contents = json.loads(manifest.read_bytes())
        contents["files"] = [f for f in contents["files"] if f["path"] != attachment]
        write_json(manifest, contents)
        with self.assertRaisesRegex(ValueError, "校验清单"):
            trial.convert(archive, **self.options)

    def test_archive_selected_roster_keeps_originals_and_identity(self):
        archive = SAMPLES / "real"
        batch = json.loads((archive / "batch.json").read_bytes())
        manifest = json.loads((archive / "manifest.json").read_bytes())
        raw = b"synthetic exchange roster"
        checksum = digest(raw)
        name = f"evidence-{checksum}.bin"
        (self.root / name).write_bytes(raw)
        manifest["files"].append(dict(path=name, sha256=checksum))
        batch["evidence_files"] = {name: checksum}
        roster = dict(source="https://example.invalid/roster", members={"600900": "2003-11-18"},
                      raw_sources={"https://example.invalid/board": name})
        batch["rosters"] = {"2025-10-31": roster}
        batch["roster_history"] = {"2025-10-31": 1}

        def convert():
            write_json(self.root / "batch.json", batch)
            manifest["files"][0]["sha256"] = digest((self.root / "batch.json").read_bytes())
            write_json(self.root / "manifest.json", manifest)
            return trial.convert(self.root, **self.options)

        result = convert()
        self.assertEqual(result["originals"][name], checksum)
        member, = result["securities"][0]["roster"]
        self.assertEqual((member["date"], member["member"]), ("2025-10-31", True))
        roster["members"]["600900"] = "2003-11-19"
        with self.assertRaisesRegex(ValueError, "身份"):
            convert()
        roster["members"] = {}
        with self.assertRaisesRegex(ValueError, "数量"):
            convert()
        roster["members"] = {"600900": "2003-11-18"}
        (self.root / name).write_bytes(b"modified")
        with self.assertRaisesRegex(ValueError, "哈希"):
            convert()


if __name__ == "__main__":
    unittest.main()
