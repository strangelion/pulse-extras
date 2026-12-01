import unittest

import market_submission as market


class MarketSubmissionTests(unittest.TestCase):
    def test_numeric_stable_selection(self):
        self.assertEqual(market.selections("companion=1.0.0")[0]["tag"], "companion-v1.0.0")
        for request in ("companion=1.0.0-beta.1", "companion=100000.0.0", "companion=1.0.0,companion=1.0.1"):
            with self.subTest(request=request), self.assertRaises(ValueError):
                market.selections(request)

    def test_multi_product_selection(self):
        items = market.selections("companion=1.0.0,vcs=1.2.3")
        self.assertEqual([item["tag"] for item in items], ["companion-v1.0.0", "vcs-v1.2.3"])

    def test_history_merge_and_immutable_version(self):
        old = {"id": "strangelion.companion", "publisher": "pin",
               "versions": [{"version": "1.0.0", "package": "old"}]}
        new = {**old, "versions": [{"version": "1.2.0", "package": "new"}]}
        result = market.merge_entry(old, new)
        self.assertEqual([v["version"] for v in result["versions"]], ["1.2.0", "1.0.0"])
        with self.assertRaises(ValueError):
            market.merge_entry(old, {**old, "versions": [{"version": "1.0.0", "package": "changed"}]})

    def test_asset_digest_required(self):
        with self.assertRaises(ValueError):
            market.asset_map({"assets": [{"name": "a.pulse-ext", "size": 1, "digest": None}]})


if __name__ == "__main__":
    unittest.main()
