from __future__ import annotations

import bz2
import csv
import gzip
import json
import tempfile
import unittest
from pathlib import Path

from build_corpus import build_corpus, clean_wikitext, lenta_documents, wiki_documents
from calculate_statistics import calculate_statistics
from validate_corpus import validate


class CorpusPipelineTests(unittest.TestCase):
    def setUp(self) -> None:
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.wiki = self.root / "wiki.xml.bz2"
        self.lenta = self.root / "lenta.csv.bz2"
        self.corpus = self.root / "corpus.jsonl.gz"

        long_text = "Информационный поиск и индексирование. " * 40
        xml = f"""<?xml version="1.0" encoding="UTF-8"?>
<mediawiki xmlns="http://www.mediawiki.org/xml/export-0.11/">
  <page><title>Тестовая статья</title><ns>0</ns><id>10</id>
    <revision><text>'''Заголовок''' {long_text} [[Категория:Поиск]]</text></revision>
  </page>
  <page><title>Перенаправление</title><ns>0</ns><id>11</id>
    <redirect title="Тестовая статья"/><revision><text>#ПЕРЕНАПРАВЛЕНИЕ [[Тестовая статья]]</text></revision>
  </page>
</mediawiki>"""
        self.wiki.write_bytes(bz2.compress(xml.encode("utf-8")))

        with bz2.open(self.lenta, "wt", encoding="utf-8", newline="") as stream:
            writer = csv.DictWriter(
                stream, fieldnames=["url", "title", "text", "topic", "tags", "date"]
            )
            writer.writeheader()
            writer.writerow(
                {
                    "url": "https://lenta.ru/news/2020/01/01/test/",
                    "title": "Тестовая новость",
                    "text": "Текст новости для проверки корректного разбора. " * 4,
                    "topic": "Наука",
                    "tags": "Технологии",
                    "date": "2020/01/01",
                }
            )
            writer.writerow(
                {
                    "url": "https://lenta.ru/news/2020/01/02/empty/",
                    "title": "Пустая новость",
                    "text": "",
                    "topic": "Наука",
                    "tags": "",
                    "date": "2020/01/02",
                }
            )

    def tearDown(self) -> None:
        self.temp.cleanup()

    def test_clean_wikitext(self) -> None:
        cleaned = clean_wikitext("'''Текст''' [[Ссылка|подпись]] <ref>источник</ref>")
        self.assertEqual(cleaned, "Текст подпись")

    def test_wikipedia_streaming_parser(self) -> None:
        documents = list(wiki_documents(self.wiki, 10))
        self.assertEqual(len(documents), 1)
        self.assertEqual(documents[0]["id"], "ruwiki:10")
        self.assertEqual(documents[0]["metadata"]["categories"], ["Поиск"])

    def test_lenta_streaming_parser(self) -> None:
        documents = list(lenta_documents(self.lenta, 10))
        self.assertEqual(len(documents), 1)
        self.assertEqual(documents[0]["source"], "lenta")
        self.assertEqual(documents[0]["metadata"]["topic"], "Наука")

    def test_complete_pipeline_statistics_and_validation(self) -> None:
        count = build_corpus(self.wiki, self.lenta, self.corpus, 10, 10)
        self.assertEqual(count, 2)
        with gzip.open(self.corpus, "rt", encoding="utf-8") as stream:
            records = [json.loads(line) for line in stream]
        self.assertEqual({record["source"] for record in records}, {"ruwiki", "lenta"})

        statistics = calculate_statistics(self.corpus, self.wiki, self.lenta)
        self.assertEqual(statistics["documents_total_count"], 2)
        self.assertEqual(statistics["sources"]["ruwiki"]["document_count"], 1)
        self.assertEqual(statistics["sources"]["lenta"]["document_count"], 1)

        counts = validate(self.corpus, min_wiki=1, min_lenta=1)
        self.assertEqual(counts["ruwiki"], 1)
        self.assertEqual(counts["lenta"], 1)


if __name__ == "__main__":
    unittest.main()
