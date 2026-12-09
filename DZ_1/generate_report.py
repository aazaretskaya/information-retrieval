#!/usr/bin/env python3
"""Generate the editable Markdown report and its PDF version from statistics.json."""

from __future__ import annotations

import argparse
import json
import shutil
import subprocess
import tempfile
from datetime import date
from pathlib import Path


STUDENT = "Зарецкая Анастасия Алексеевна"
GROUP = "М8О-401Б-23"


def integer(value: int | float) -> str:
    return f"{int(value):,}".replace(",", " ")


def decimal(value: int | float) -> str:
    return f"{value:,.1f}".replace(",", " ").replace(".", ",")


def source_row(source: dict) -> list[str]:
    return [
        integer(source["document_count"]),
        integer(source["source_file_size_bytes"]),
        integer(source["extracted_text_size_bytes"]),
        integer(source["extracted_text_word_count"]),
        decimal(source["average_source_bytes_per_document"]),
        decimal(source["average_extracted_text_words"]),
        decimal(source["average_extracted_text_size_bytes"]),
    ]


def build_markdown(stats: dict) -> str:
    wiki = stats["sources"]["ruwiki"]
    lenta = stats["sources"]["lenta"]
    total = stats["documents_total_count"]
    today = date.today().strftime("%d.%m.%Y")
    w = source_row(wiki)
    l = source_row(lenta)
    total_average_source_bytes = decimal(
        stats["average_source_bytes_per_document_total"]
    )
    total_average_words = decimal(stats["average_extracted_text_words_total"])
    total_average_bytes = decimal(stats["average_extracted_text_size_bytes_total"])
    return f"""# Лабораторная работа № 1

## Добыча корпуса документов

**Студент:** {STUDENT}  
**Группа:** {GROUP}  
**Дата:** {today}  
**Отметка о сдаче:** ____________________  
**Оценка:** ____________________

## 1. Задание

Подготовить фиксированный корпус не менее чем из двух источников, изучить
структуру исходных документов и метаданных, выделить текст и рассчитать
статистические характеристики. Для каждого источника необходимо указать
доступную внешнюю поисковую систему, привести примеры запросов и описать
ограничения выдачи.

## 2. Источники данных

### 2.1. Русская Википедия

Первый источник — русскоязычные энциклопедические статьи Википедии. Исходные
данные представлены XML-архивом в UTF-8. Одна страница содержит идентификатор,
заголовок, пространство имён, ревизию, текст MediaWiki и служебные поля.
В корпус включались содержательные страницы основного пространства имён;
перенаправления, служебные страницы и тексты короче 1000 символов исключались.

Источник: <https://ru.wikipedia.org/>.

### 2.2. Lenta.ru

Второй источник — русскоязычные новостные материалы Lenta.ru. Исходные данные
представлены CSV-архивом в UTF-8. Одна строка соответствует одной публикации и
содержит URL, дату, заголовок, текст, тематическую рубрику и тег. Набор охватывает
публикации разных тематик за длительный временной период.

Описание открытого набора: <https://github.com/yutkin/Lenta.Ru-News-Dataset>.

## 3. Метод решения

Обработка выполняется потоково, поэтому весь корпус не размещается в оперативной
памяти. Архив Википедии заранее размещается в каталоге `vikipedia/`, а
`prepare_sources.py` загружает открытый набор Lenta.ru. Очистка обоих источников
выполняется в `build_corpus.py`. XML разбирается с помощью событийного парсера.
Из текста Википедии
удаляются комментарии, ссылки, шаблоны, HTML-элементы и служебные символы.
CSV Lenta.ru читается построчно; пробельные последовательности нормализуются,
а записи с пустыми полями или текстом короче 100 символов отбрасываются.

Результат хранится в `corpus.jsonl.gz`. Каждая строка — самостоятельный JSON-объект
с полями `id`, `source`, `language`, `title`, `url`, `text`, `metadata`. Такой
формат подходит для последующей индексации: записи можно читать последовательно,
не распаковывая весь файл и не загружая его целиком в память.

## 4. Журнал выполнения

1. Для корпуса выбраны два русскоязычных источника: энциклопедические статьи
   Википедии и новостные публикации Lenta.ru.
2. Форматы источников различаются: XML с MediaWiki-разметкой и CSV с готовыми
   полями. Для них реализованы отдельные потоковые обработчики и единая выходная
   схема.
3. Для воспроизводимости подготовлены загрузка исходного файла Lenta.ru,
   построение корпуса из обоих источников, расчёт статистики, проверка структуры
   и генерация отчёта.

## 5. План тестирования

1. Разобрать небольшой XML-пример и проверить исключение перенаправлений.
2. Проверить очистку MediaWiki-разметки и сохранение заголовка, URL и категорий.
3. Разобрать небольшой CSV-пример Lenta.ru и проверить перенос метаданных.
4. Построить объединённый сжатый JSONL-корпус на тестовых данных.
5. Проверить обязательные поля, UTF-8, допустимые значения `source` и непустой текст.
6. Рассчитать статистику тестового корпуса и сравнить количество документов по
   источникам с ожидаемым.
7. Для полного корпуса проверить не менее 1 400 000 документов Википедии и более
   500 000 документов Lenta.ru.

Автотесты выполняются командой `make test`; полный сценарий — `./run_all.sh`.

## 6. Результаты

Все размеры указаны в байтах, количество слов — в словах. Размер исходного файла
показывает объём соответствующего архива, а размер текста — объём извлечённого
текста в UTF-8 без JSON-полей.

| Источник | Документов | Исходные данные, байт | Выделенный текст, байт | Слов в тексте |
|---|---:|---:|---:|---:|
| Русская Википедия | {w[0]} | {w[1]} | {w[2]} | {w[3]} |
| Lenta.ru | {l[0]} | {l[1]} | {l[2]} | {l[3]} |
| **Всего** | **{integer(total)}** | **{integer(stats['source_files_size_bytes_total'])}** | **{integer(stats['text_bytes_total'])}** | **{integer(stats['text_words_total_count'])}** |

| Источник | Исходная запись, байт | Текст, слов | Текст, байт |
|---|---:|---:|---:|
| Русская Википедия | {w[4]} | {w[5]} | {w[6]} |
| Lenta.ru | {l[4]} | {l[5]} | {l[6]} |
| **Весь корпус** | **{total_average_source_bytes}** | **{total_average_words}** | **{total_average_bytes}** |

Средний размер исходной записи рассчитан как размер соответствующего сжатого
архива, делённый на количество принятых документов. Это оценка объёма исходных
данных на документ, а не размер отдельной распакованной XML-страницы или CSV-строки.

Размер итогового файла `corpus.jsonl.gz` —
**{integer(stats['corpus_file_size_bytes'])} байт**. Второй источник содержит
**{integer(lenta['document_count'])} документов**, поэтому требование преподавателя
«более 500 000 документов» выполнено. Общий объём корпуса —
**{integer(total)} документов**.

## 7. Существующие поисковые системы и примеры запросов

### Русская Википедия

- встроенный поиск: `информационный поиск`;
- встроенный поиск: `машинное обучение алгоритмы`;
- Google: `site:ru.wikipedia.org \"обратный индекс\"`.

Ограничения: встроенный поиск учитывает морфологию и перенаправления, поэтому его
результат не является простым точным совпадением; качество зависит от полноты и
структуры статей; списки и неоднозначные названия могут занимать высокие позиции.

### Lenta.ru

- поиск Lenta.ru: `искусственный интеллект`;
- поиск Lenta.ru: `космический аппарат`;
- Google: `site:lenta.ru/news \"информационная безопасность\"`.

Ограничения: внешний поиск может индексировать не все старые страницы; результаты
зависят от даты обновления индекса и алгоритма ранжирования; одинаковое событие
может быть представлено несколькими близкими публикациями; поиск по сайту и Google
могут давать разный порядок документов.

На этой лабораторной работе собственная ранжирующая поисковая система ещё не
строится, поэтому метрики P, DCG, NDCG и ERR к результату работы неприменимы.
Вместо этого проверяются полнота корпуса, корректность выделения текста и
воспроизводимость обработки.

## 8. Выводы

Подготовлен единый русскоязычный корпус из двух независимых источников: русской
Википедии и Lenta.ru. Коллекция Lenta.ru содержит более 500 000 документов.
Потоковая обработка позволяет работать с объёмом, который не
помещается целиком в оперативную память. Единая JSONL-схема сохраняет текст,
идентификатор, исходный URL и полезные метаданные для последующих лабораторных работ.

Основные ограничения: очистка MediaWiki-разметки основана на регулярных выражениях
и может оставлять редкие сложные конструкции; в новостном наборе встречаются очень
короткие материалы и тематически близкие публикации; объёмы источников различаются.
В дальнейшем качество можно повысить специализированным парсером MediaWiki,
дедупликацией близких новостей и отдельным анализом распределения тематик.
"""


def find_font() -> tuple[str, Path]:
    candidates = [
        Path("/System/Library/Fonts/Supplemental/Arial.ttf"),
        Path("/Library/Fonts/Arial.ttf"),
        Path("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"),
        Path("/usr/local/share/fonts/DejaVuSans.ttf"),
    ]
    bold_candidates = [
        Path("/System/Library/Fonts/Supplemental/Arial Bold.ttf"),
        Path("/Library/Fonts/Arial Bold.ttf"),
        Path("/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"),
        Path("/usr/local/share/fonts/DejaVuSans-Bold.ttf"),
    ]
    regular = next((path for path in candidates if path.is_file()), None)
    bold = next((path for path in bold_candidates if path.is_file()), None)
    if regular is None or bold is None:
        raise RuntimeError("Не найден шрифт с поддержкой кириллицы (Arial/DejaVu Sans)")
    return str(regular), bold


def build_pdf_with_pandoc(markdown: Path, output: Path) -> None:
    pandoc = shutil.which("pandoc")
    xelatex = shutil.which("xelatex")
    if pandoc is None or xelatex is None:
        raise RuntimeError(
            "Для PDF установите reportlab либо Pandoc и XeLaTeX. "
            "Markdown-версия отчёта уже создана."
        )
    source = markdown.read_text(encoding="utf-8")
    body_start = source.index("## 1. Задание")
    body = source[body_start:]
    body = body.replace(
        "| Источник | Документов | Исходные данные, байт | Выделенный текст, байт | Слов в тексте |",
        "\\small\n\n| Источник | Документов | Исходные данные, байт | Выделенный текст, байт | Слов в тексте |",
        1,
    )
    body = body.replace(
        "\n\nРазмер итогового файла", "\n\n\\normalsize\n\nРазмер итогового файла", 1
    )
    title_page = rf"""\begin{{titlepage}}
\begin{{center}}
МОСКОВСКИЙ АВИАЦИОННЫЙ ИНСТИТУТ

\vspace*{{45mm}}
{{\LARGE\bfseries Лабораторная работа № 1\par}}
\vspace{{5mm}}
{{\Large\bfseries Добыча корпуса документов\par}}
\end{{center}}

\vspace{{35mm}}
\begin{{flushright}}
Студент: {STUDENT}\\
Группа: {GROUP}\\
Отметка о сдаче: \rule{{45mm}}{{0.4pt}}\\
Оценка: \rule{{45mm}}{{0.4pt}}
\end{{flushright}}

\vfill
\begin{{center}}Москва, {date.today().year}\end{{center}}
\end{{titlepage}}
\tableofcontents
\newpage
"""
    with tempfile.TemporaryDirectory(prefix="dz1-report-") as directory:
        pdf_source = Path(directory) / "report.md"
        pdf_source.write_text(title_page + "\n" + body, encoding="utf-8")
        subprocess.run(
            [
                pandoc,
                str(pdf_source),
                "--from",
                "markdown+raw_tex",
                "--output",
                str(output.resolve()),
                "--pdf-engine",
                xelatex,
                "--variable",
                "mainfont=Arial",
                "--variable",
                "monofont=Arial",
                "--variable",
                "geometry:margin=25mm",
                "--variable",
                "fontsize=11pt",
                "--variable",
                "papersize=a4",
                "--metadata",
                "lang=ru-RU",
            ],
            check=True,
        )


def build_pdf(stats: dict, output: Path, markdown: Path) -> None:
    # Prefer the inspected academic layout when Pandoc and XeLaTeX are present.
    # ReportLab remains a portable fallback for a clean Python environment.
    if shutil.which("pandoc") is not None and shutil.which("xelatex") is not None:
        build_pdf_with_pandoc(markdown, output)
        return

    try:
        from reportlab.lib import colors
        from reportlab.lib.enums import TA_CENTER
        from reportlab.lib.pagesizes import A4
        from reportlab.lib.styles import ParagraphStyle, getSampleStyleSheet
        from reportlab.lib.units import mm
        from reportlab.pdfbase import pdfmetrics
        from reportlab.pdfbase.ttfonts import TTFont
        from reportlab.platypus import (
            PageBreak,
            Paragraph,
            SimpleDocTemplate,
            Spacer,
            Table,
            TableStyle,
        )
    except ImportError:
        build_pdf_with_pandoc(markdown, output)
        return

    regular_path, bold_path = find_font()
    pdfmetrics.registerFont(TTFont("ReportRegular", regular_path))
    pdfmetrics.registerFont(TTFont("ReportBold", str(bold_path)))

    styles = getSampleStyleSheet()
    body = ParagraphStyle(
        "BodyRU",
        parent=styles["BodyText"],
        fontName="ReportRegular",
        fontSize=10.5,
        leading=15,
        spaceAfter=6,
    )
    heading1 = ParagraphStyle(
        "Heading1RU",
        parent=styles["Heading1"],
        fontName="ReportBold",
        fontSize=15,
        leading=19,
        spaceBefore=12,
        spaceAfter=7,
    )
    heading2 = ParagraphStyle(
        "Heading2RU",
        parent=styles["Heading2"],
        fontName="ReportBold",
        fontSize=12,
        leading=15,
        spaceBefore=8,
        spaceAfter=5,
    )
    title = ParagraphStyle(
        "TitleRU",
        parent=styles["Title"],
        fontName="ReportBold",
        fontSize=20,
        leading=25,
        alignment=TA_CENTER,
    )
    centered = ParagraphStyle("CenteredRU", parent=body, alignment=TA_CENTER)

    document = SimpleDocTemplate(
        str(output),
        pagesize=A4,
        rightMargin=20 * mm,
        leftMargin=25 * mm,
        topMargin=20 * mm,
        bottomMargin=20 * mm,
        title="Лабораторная работа № 1. Добыча корпуса документов",
        author=STUDENT,
    )

    def footer(canvas, doc) -> None:
        canvas.saveState()
        canvas.setFont("ReportRegular", 8)
        canvas.setFillColor(colors.HexColor("#666666"))
        canvas.drawString(25 * mm, 10 * mm, f"{STUDENT}, {GROUP}")
        canvas.drawRightString(190 * mm, 10 * mm, f"Страница {doc.page}")
        canvas.restoreState()

    story = [
        Spacer(1, 28 * mm),
        Paragraph("МОСКОВСКИЙ АВИАЦИОННЫЙ ИНСТИТУТ", centered),
        Spacer(1, 40 * mm),
        Paragraph("Лабораторная работа № 1", title),
        Spacer(1, 5 * mm),
        Paragraph("Добыча корпуса документов", title),
        Spacer(1, 34 * mm),
        Paragraph(f"Студент: {STUDENT}", body),
        Paragraph(f"Группа: {GROUP}", body),
        Paragraph("Отметка о сдаче: ____________________", body),
        Paragraph("Оценка: ____________________", body),
        Spacer(1, 22 * mm),
        Paragraph(f"Москва, {date.today().year}", centered),
        PageBreak(),
    ]

    wiki = stats["sources"]["ruwiki"]
    lenta = stats["sources"]["lenta"]

    def p(text: str) -> None:
        story.append(Paragraph(text, body))

    story.append(Paragraph("1. Задание", heading1))
    p(
        "Подготовить фиксированный корпус не менее чем из двух источников, "
        "изучить структуру документов и метаданных, выделить текст и рассчитать "
        "статистические характеристики. Для каждого источника указать доступную "
        "внешнюю поисковую систему, примеры запросов и ограничения выдачи."
    )
    story.append(Paragraph("2. Источники данных", heading1))
    story.append(Paragraph("2.1. Русская Википедия", heading2))
    p(
        "Русскоязычные энциклопедические статьи представлены XML-архивом в UTF-8. "
        "Страница содержит идентификатор, заголовок, пространство имён, ревизию, "
        "текст MediaWiki и служебные поля. В корпус включены содержательные страницы "
        "основного пространства имён; перенаправления, служебные страницы и тексты "
        "короче 1000 символов исключены. Источник: https://ru.wikipedia.org/."
    )
    story.append(Paragraph("2.2. Lenta.ru", heading2))
    p(
        "Русскоязычные новостные материалы представлены CSV-архивом в UTF-8. "
        "Одна строка соответствует публикации и содержит URL, дату, заголовок, "
        "текст, тематическую рубрику и тег. Описание открытого набора: "
        "https://github.com/yutkin/Lenta.Ru-News-Dataset."
    )
    story.append(Paragraph("3. Метод решения", heading1))
    p(
        "Обработка выполняется потоково, поэтому весь корпус не размещается в "
        "оперативной памяти. Архив Википедии заранее размещается в каталоге "
        "vikipedia/, а prepare_sources.py загружает открытый набор Lenta.ru. "
        "Очистка обоих источников выполняется в build_corpus.py. XML разбирается "
        "событийным парсером; из MediaWiki-текста "
        "удаляются комментарии, ссылки, шаблоны, HTML-элементы и служебные символы. "
        "CSV Lenta.ru читается построчно, пробелы нормализуются, пустые записи "
        "отбрасываются. Результат хранится в corpus.jsonl.gz: одна строка — один "
        "JSON-объект с полями id, source, language, title, url, text и metadata."
    )
    story.append(Paragraph("4. Журнал выполнения", heading1))
    for item in (
        "1. Для корпуса выбраны два русскоязычных источника: энциклопедические статьи Википедии и новостные публикации Lenta.ru.",
        "2. Для XML с MediaWiki-разметкой и CSV с готовыми полями реализованы отдельные потоковые обработчики и единая выходная схема.",
        "3. Подготовлены загрузка исходного файла Lenta.ru, построение корпуса из обоих источников, расчёт статистики, проверка структуры и генерация отчёта.",
    ):
        p(item)
    story.append(Paragraph("5. План тестирования", heading1))
    tests = (
        "разбор XML и исключение перенаправлений;",
        "очистка MediaWiki-разметки и сохранение метаданных;",
        "разбор CSV Lenta.ru и перенос даты, рубрики и тега;",
        "построение объединённого сжатого JSONL на тестовых данных;",
        "проверка обязательных полей, UTF-8 и непустого текста;",
        "сверка статистики по источникам;",
        "проверка полного корпуса: не менее 1 400 000 документов Википедии и более 500 000 документов Lenta.ru.",
    )
    for index, item in enumerate(tests, start=1):
        p(f"{index}. {item}")
    p("Автотесты выполняются командой make test; полный сценарий — ./run_all.sh.")
    story.append(Paragraph("6. Результаты", heading1))
    totals_table_data = [
        ["Источник", "Документов", "Исходные данные, байт", "Выделенный текст, байт", "Слов в тексте"],
        [
            "Русская Википедия",
            integer(wiki["document_count"]),
            integer(wiki["source_file_size_bytes"]),
            integer(wiki["extracted_text_size_bytes"]),
            integer(wiki["extracted_text_word_count"]),
        ],
        [
            "Lenta.ru",
            integer(lenta["document_count"]),
            integer(lenta["source_file_size_bytes"]),
            integer(lenta["extracted_text_size_bytes"]),
            integer(lenta["extracted_text_word_count"]),
        ],
        [
            "Всего",
            integer(stats["documents_total_count"]),
            integer(stats["source_files_size_bytes_total"]),
            integer(stats["text_bytes_total"]),
            integer(stats["text_words_total_count"]),
        ],
    ]
    averages_table_data = [
        ["Источник", "Исходная запись, байт", "Текст, слов", "Текст, байт"],
        [
            "Русская Википедия",
            decimal(wiki["average_source_bytes_per_document"]),
            decimal(wiki["average_extracted_text_words"]),
            decimal(wiki["average_extracted_text_size_bytes"]),
        ],
        [
            "Lenta.ru",
            decimal(lenta["average_source_bytes_per_document"]),
            decimal(lenta["average_extracted_text_words"]),
            decimal(lenta["average_extracted_text_size_bytes"]),
        ],
        [
            "Весь корпус",
            decimal(stats["average_source_bytes_per_document_total"]),
            decimal(stats["average_extracted_text_words_total"]),
            decimal(stats["average_extracted_text_size_bytes_total"]),
        ],
    ]

    def style_table(table: Table) -> None:
        table.setStyle(
            TableStyle(
                [
                    ("FONTNAME", (0, 0), (-1, -1), "ReportRegular"),
                    ("FONTNAME", (0, 0), (-1, 0), "ReportBold"),
                    ("FONTNAME", (0, -1), (-1, -1), "ReportBold"),
                    ("FONTSIZE", (0, 0), (-1, -1), 7.8),
                    ("BACKGROUND", (0, 0), (-1, 0), colors.HexColor("#DCE6F1")),
                    ("GRID", (0, 0), (-1, -1), 0.4, colors.HexColor("#777777")),
                    ("ALIGN", (1, 1), (-1, -1), "RIGHT"),
                    ("VALIGN", (0, 0), (-1, -1), "MIDDLE"),
                    ("TOPPADDING", (0, 0), (-1, -1), 4),
                    ("BOTTOMPADDING", (0, 0), (-1, -1), 4),
                ]
            )
        )

    totals_table = Table(
        totals_table_data, colWidths=[36 * mm, 27 * mm, 34 * mm, 36 * mm, 32 * mm]
    )
    averages_table = Table(
        averages_table_data, colWidths=[42 * mm, 46 * mm, 38 * mm, 39 * mm]
    )
    style_table(totals_table)
    style_table(averages_table)
    story.extend(
        [totals_table, Spacer(1, 4 * mm), averages_table, Spacer(1, 4 * mm)]
    )
    p(
        "Средний размер исходной записи рассчитан как размер соответствующего "
        "сжатого архива, делённый на количество принятых документов. Это оценка "
        "объёма исходных данных на документ, а не размер отдельной распакованной "
        "XML-страницы или CSV-строки."
    )
    p(
        f"Размер итогового файла corpus.jsonl.gz — {integer(stats['corpus_file_size_bytes'])} байт. "
        f"Второй источник содержит {integer(lenta['document_count'])} документов, "
        "поэтому требование «более 500 000 документов» выполнено."
    )
    story.append(Paragraph("7. Существующие поисковые системы", heading1))
    story.append(Paragraph("Русская Википедия", heading2))
    p(
        "Примеры: встроенный поиск «информационный поиск»; встроенный поиск "
        "«машинное обучение алгоритмы»; Google: site:ru.wikipedia.org \"обратный индекс\". "
        "Ограничения: учитываются морфология и перенаправления; списки и неоднозначные "
        "названия могут занимать высокие позиции."
    )
    story.append(Paragraph("Lenta.ru", heading2))
    p(
        "Примеры: поиск по сайту «искусственный интеллект»; поиск по сайту "
        "«космический аппарат»; Google: site:lenta.ru/news \"информационная безопасность\". "
        "Ограничения: внешняя система может индексировать не все старые страницы; "
        "порядок зависит от обновления индекса и ранжирования; одно событие может быть "
        "представлено несколькими близкими публикациями."
    )
    p(
        "Собственная ранжирующая система на этой работе ещё не строится, поэтому "
        "метрики P, DCG, NDCG и ERR неприменимы. Проверяются полнота корпуса, "
        "корректность выделения текста и воспроизводимость обработки."
    )
    story.append(Paragraph("8. Выводы", heading1))
    p(
        "Подготовлен единый русскоязычный корпус из русской Википедии и Lenta.ru. "
        "Коллекция Lenta.ru содержит более 500 000 документов. "
        "Потоковая обработка позволяет работать с объёмом, который не помещается "
        "целиком в оперативную память, а единая JSONL-схема сохраняет текст, "
        "идентификатор, URL и метаданные для последующих работ."
    )
    p(
        "Ограничения: очистка MediaWiki-разметки может оставлять редкие сложные "
        "конструкции; среди новостей встречаются короткие и тематически близкие "
        "публикации. Возможные улучшения — специализированный MediaWiki-парсер, "
        "дедупликация близких новостей и анализ распределения тематик."
    )
    document.build(story, onFirstPage=footer, onLaterPages=footer)


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--statistics", type=Path, default=Path("statistics.json"))
    parser.add_argument("--markdown", type=Path, default=Path("REPORT.md"))
    parser.add_argument("--pdf", type=Path, default=Path("REPORT.pdf"))
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    stats = json.loads(args.statistics.read_text(encoding="utf-8"))
    args.markdown.write_text(build_markdown(stats), encoding="utf-8")
    build_pdf(stats, args.pdf, args.markdown)
    print(f"Созданы {args.markdown} и {args.pdf}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
