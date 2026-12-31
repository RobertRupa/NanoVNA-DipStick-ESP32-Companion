import json
from html.parser import HTMLParser
from pathlib import Path
import unittest
from xml.etree import ElementTree

ROOT = Path(__file__).resolve().parents[1] / "webflasher"
BASE = "https://robertrupa.github.io/NanoVNA-DipStick-ESP32-Companion/"


class Page(HTMLParser):
    def __init__(self, path):
        super().__init__()
        self.meta = {}
        self.canonicals = []
        self.schemas = []
        self.schema = None
        self.title_count = 0
        self.h1_count = 0
        self.feed(path.read_text(encoding="utf-8"))

    def handle_starttag(self, tag, attrs):
        attrs = dict(attrs)
        if tag == "meta":
            key = attrs.get("name", attrs.get("property"))
            if key:
                self.meta[key] = attrs.get("content")
        if tag == "link" and attrs.get("rel") == "canonical":
            self.canonicals.append(attrs["href"])
        if tag == "script" and attrs.get("type") == "application/ld+json":
            self.schema = ""
        if tag == "title":
            self.title_count += 1
        if tag == "h1":
            self.h1_count += 1

    def handle_data(self, data):
        if self.schema is not None:
            self.schema += data

    def handle_endtag(self, tag):
        if tag == "script" and self.schema is not None:
            self.schemas.append(json.loads(self.schema))
            self.schema = None


class SEOTests(unittest.TestCase):
    def test_metadata_and_schema(self):
        for name, url, kind in [
            ("index.html", BASE, "WebApplication"),
            ("project.html", BASE + "project.html", "SoftwareSourceCode"),
        ]:
            with self.subTest(page=name):
                page = Page(ROOT / name)
                self.assertEqual(page.canonicals, [url])
                self.assertEqual(page.title_count, 1)
                self.assertEqual(page.h1_count, 1)
                self.assertEqual(page.meta["og:url"], url)
                self.assertEqual(page.meta["twitter:card"], "summary_large_image")
                self.assertTrue(page.meta["description"])
                self.assertEqual(page.schemas[0]["@type"], kind)
                self.assertEqual(page.schemas[0]["url"], url)

    def test_sitemap(self):
        tree = ElementTree.parse(ROOT / "sitemap.xml")
        urls = [x.text for x in tree.findall(".//{http://www.sitemaps.org/schemas/sitemap/0.9}loc")]
        self.assertEqual(set(urls), {BASE, BASE + "project.html"})


if __name__ == "__main__":
    unittest.main()
