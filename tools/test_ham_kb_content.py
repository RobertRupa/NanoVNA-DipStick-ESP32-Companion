import json
import re
import unittest
from html.parser import HTMLParser
from pathlib import Path, PurePosixPath
from urllib.parse import urlsplit


REPOSITORY_ROOT = Path(__file__).resolve().parents[1]
HAM_KB_ROOT = REPOSITORY_ROOT / "docs/ham-kb"
REGION_ID = re.compile(r"[a-z0-9-]{1,24}\Z")
ARTICLE_PATH = re.compile(
    r"regions/([a-z0-9-]{1,24})/topics/[a-z0-9-]+/sections/[a-z0-9-]+\.html\Z"
)
FORMULA_ARTICLES = {
    "rf-basics",
    "frequency-wavelength",
    "power-decibels",
    "impedance-resonance",
    "spectrum",
    "modulation",
    "propagation",
    "antenna-basics",
    "antenna-construction",
    "antenna-calculators",
    "am-fm-radio",
    "morse-generator",
    "repeater-operation",
    "feed-lines",
    "measurement-workflow",
    "satellite-operations",
}
PRACTICAL_GUIDE_ARTICLES = {
    "antenna-basics",
    "antenna-construction",
    "antenna-calculators",
    "am-fm-radio",
    "receiving-radio-services",
    "communication-protocols",
    "morse-generator",
    "repeater-operation",
    "feed-lines",
    "station-components",
    "communications-modes",
    "operating-procedure",
    "station-safety",
    "measurement-workflow",
    "troubleshooting",
    "satellite-operations",
    "emergency-comms",
}
REGULATORY_ARTICLES = {
    "licensing-band-plans",
    "eu-cept-framework",
    "poland-licensing",
    "receiving-radio-services",
    "repeater-operation",
}


class ArticleAudit(HTMLParser):
    def __init__(self):
        super().__init__()
        self.figure_count = 0
        self.images = []
        self.examples = 0
        self.use_cases = 0
        self.formulas = 0
        self.reference_lists = 0
        self.reference_citations = 0
        self.external_resource_links = []
        self.unsafe_features = []
        self.root_section_ids = []
        self.text = []
        self.section_depth = 0
        self.in_references = False

    def handle_starttag(self, tag, attributes):
        values = dict(attributes)
        classes = set(values.get("class", "").split())
        if tag == "section":
            if self.section_depth == 0 and values.get("id"):
                self.root_section_ids.append(values["id"])
            self.section_depth += 1
        if tag == "figure":
            self.figure_count += 1
        if tag == "img" and values.get("src"):
            self.images.append(values["src"])
        if "example" in classes:
            self.examples += 1
        if "use-case" in classes:
            self.use_cases += 1
        if "formula" in classes:
            self.formulas += 1
        if tag in {"ol", "ul"} and "references" in classes:
            self.reference_lists += 1
            self.in_references = True
        if tag == "a" and values.get("href"):
            parsed = urlsplit(values["href"])
            if parsed.scheme or parsed.netloc:
                if tag == "a" and parsed.scheme in {"http", "https"} and self.in_references:
                    self.reference_citations += 1
                else:
                    self.external_resource_links.append(values["href"])
        if tag in {"script", "iframe", "object", "embed"}:
            self.unsafe_features.append(tag)
        if any(name.lower().startswith("on") for name, _ in attributes):
            self.unsafe_features.append("inline event handler")

    def handle_endtag(self, tag):
        if tag == "section" and self.section_depth:
            self.section_depth -= 1
        if tag in {"ol", "ul"} and self.in_references:
            self.in_references = False

    def handle_data(self, data):
        self.text.append(data)


class HamKbContentTest(unittest.TestCase):
    def setUp(self):
        self.region_index = json.loads(
            (HAM_KB_ROOT / "regions/index.json").read_text(encoding="utf-8")
        )

    def test_region_index_and_catalog_paths_are_complete(self):
        regions = self.region_index["regions"]
        region_ids = [region["id"] for region in regions]
        self.assertEqual(len(region_ids), len(set(region_ids)))
        self.assertIn(self.region_index["defaultRegion"], region_ids)

        for region in regions:
            region_id = region["id"]
            self.assertRegex(region_id, REGION_ID)
            self.assertEqual(region["catalog"], f"regions/{region_id}/topics/catalog.json")
            catalog = json.loads((HAM_KB_ROOT / region["catalog"]).read_text(encoding="utf-8"))
            article_paths = set()
            article_ids = set()
            self.assertTrue(catalog["topics"])
            for topic in catalog["topics"]:
                self.assertRegex(topic["id"], REGION_ID)
                self.assertTrue(topic["title"].strip())
                self.assertTrue(topic["sections"])
                for article in topic["sections"]:
                    self.assertRegex(article["id"], REGION_ID)
                    self.assertNotIn(article["id"], article_ids)
                    self.assertTrue(article["title"].strip())
                    match = ARTICLE_PATH.fullmatch(article["path"])
                    self.assertIsNotNone(match, article["path"])
                    self.assertEqual(match.group(1), region_id)
                    self.assertNotIn(article["path"], article_paths)
                    self.assertTrue((HAM_KB_ROOT / article["path"]).is_file(), article["path"])
                    article_paths.add(article["path"])
                    article_ids.add(article["id"])

            actual_paths = {
                path.relative_to(HAM_KB_ROOT).as_posix()
                for path in (HAM_KB_ROOT / "regions" / region_id / "topics").glob("**/sections/*.html")
            }
            self.assertEqual(article_paths, actual_paths)

    def test_each_article_has_local_illustration_example_use_case_and_citations(self):
        for region in self.region_index["regions"]:
            catalog = json.loads((HAM_KB_ROOT / region["catalog"]).read_text(encoding="utf-8"))
            for topic in catalog["topics"]:
                for article in topic["sections"]:
                    with self.subTest(region=region["id"], article=article["id"]):
                        path = HAM_KB_ROOT / article["path"]
                        audit = ArticleAudit()
                        audit.feed(path.read_text(encoding="utf-8"))
                        self.assertEqual(audit.root_section_ids, [article["id"]])
                        self.assertGreater(audit.figure_count, 0)
                        self.assertTrue(audit.images, "article figure must include a local illustration")
                        self.assertGreater(audit.examples, 0)
                        self.assertGreater(audit.use_cases, 0)
                        self.assertGreater(audit.reference_lists, 0)
                        self.assertGreater(audit.reference_citations, 0)
                        self.assertFalse(audit.external_resource_links)
                        self.assertFalse(audit.unsafe_features)
                        if article["id"] in REGULATORY_ARTICLES:
                            article_text = " ".join(audit.text).casefold()
                            self.assertIn("jurisdiction", article_text)
                            self.assertIn("last reviewed", article_text)
                            self.assertIn("2026-12-27", path.read_text(encoding="utf-8"))
                            self.assertIn("official authority", article_text)
                        for image in audit.images:
                            image_path = PurePosixPath(image)
                            self.assertFalse(image_path.is_absolute(), image)
                            self.assertNotIn("..", image_path.parts, image)
                            self.assertTrue((HAM_KB_ROOT / image_path).is_file(), image)
                        if article["id"] in FORMULA_ARTICLES:
                            self.assertGreater(audit.formulas, 0)

    def test_catalog_covers_the_planned_foundations_and_practical_guides(self):
        catalog = json.loads(
            (HAM_KB_ROOT / "regions/global/topics/catalog.json").read_text(encoding="utf-8")
        )
        article_ids = {
            article["id"]
            for topic in catalog["topics"]
            for article in topic["sections"]
        }
        self.assertTrue(FORMULA_ARTICLES.issubset(article_ids))
        self.assertTrue(PRACTICAL_GUIDE_ARTICLES.issubset(article_ids))

    def test_restricted_service_examples_are_receive_only(self):
        path = HAM_KB_ROOT / "regions/global/topics/receivers-and-protocols/sections/receiving-radio-services.html"
        text = path.read_text(encoding="utf-8").casefold()
        self.assertIn("not a worldwide allocation", text)
        self.assertIn("receive only", text)
        self.assertIn("never key", text)
        self.assertIn("keep the transmitter disabled", text)
        self.assertIn("not legal advice or permission to transmit", text)


if __name__ == "__main__":
    unittest.main()