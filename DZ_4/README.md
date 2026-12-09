# DZ_4: токенизация, закон Ципфа и поиск без учёта словоформ

Работа использует единый русскоязычный корпус из `DZ_1`:

- Wikipedia — 1 430 011 документов;
- Lenta.ru — 799 487 документов;
- всего — 2 229 498 документов.

Исходный файл корпуса — `corpus.jsonl.gz`. Каждая строка содержит поля `id`,
`source`, `language`, `title`, `url`, `text` и `metadata`.

Основная реализация написана на C++17. Токенизатор, стеммер, индекс, поиск,
метрики и HTTP-сервер находятся в `src/`; Python применяется только для
потоковой подготовки корпуса и построения графиков. Корпус и индекс не нужно
целиком загружать в оперативную память.

## Возможности

- Unicode-токенизация русского и латинского текста;
- статистика количества и средней длины токенов;
- измерение скорости и зависимости времени от объёма корпуса;
- распределение частот и графики закона Ципфа;
- SPIMI-построение индекса блоками с последующим слиянием;
- ранжирование BM25;
- режимы `raw`, `stem` и `mixed`;
- оценка `P@K`, `DCG@K`, `NDCG@K` и `ERR@K`;
- консольный и веб-поиск;
- сохранение источника и URL каждого документа;
- кликабельные ссылки на Wikipedia и Lenta.ru в веб-интерфейсе;
- 79 модульных и интеграционных тестов на C++.

## Требования

- macOS или Linux;
- C++17 (`clang++` или `g++`);
- `make`;
- Python 3.8+;
- примерно 25–30 ГБ свободного места для полного прогона. Основную часть
  занимают распакованный промежуточный TSV и два индекса.

## Расположение корпуса

Если папки расположены так:

```text
Information_search/
├── DZ_1/
│   └── corpus.jsonl.gz
└── DZ_4/
```

то путь к корпусу из `DZ_4` равен `../DZ_1/corpus.jsonl.gz`.

Текущий корпус Анастасии находится здесь:

```text
/Users/anastasia/MAI/semester_7/Information_search/DZ_1/corpus.jsonl.gz
```

## Установка и тесты

```bash
cd /Users/anastasia/MAI/semester_7/Information_search/DZ_4
chmod +x scripts/*.sh

python3 -m venv .venv
source .venv/bin/activate
python3 -m pip install -r requirements.txt

make test
```

Ожидаемый итог: `79 test(s) ran` и `79 PASSED`.

## Быстрый проверочный прогон

Команда обработает первые 10 000 документов корпуса, посчитает
статистику, построит графики и создаст оба индекса:

```bash
CORPUS=../DZ_1/corpus.jsonl.gz \
LIMIT=10000 \
SIZES="1000 2000 5000 10000" \
scripts/run_all.sh
```

Или с абсолютным путём:

```bash
CORPUS=/Users/anastasia/MAI/semester_7/Information_search/DZ_1/corpus.jsonl.gz \
LIMIT=10000 \
SIZES="1000 2000 5000 10000" \
scripts/run_all.sh
```

## Полный прогон по 2 229 498 документам

```bash
CORPUS=../DZ_1/corpus.jsonl.gz scripts/run_all.sh
```

Ограничение отсутствует, потому что `LIMIT` не задан. Полный прогон может
занять продолжительное время. Не закрывайте терминал и не удаляйте
`results/corpus.tsv`, пока строятся индексы.

Результаты будут записаны в `results/`:

```text
results/
├── corpus.tsv
├── stats.txt
├── scaling.tsv
├── scaling.png
├── zipf_raw.tsv
├── zipf_raw.png
├── zipf_stem.tsv
├── zipf_stem.png
├── idx_raw/
└── idx_stem/
```

Промежуточный TSV имеет формат:

```text
заголовок<TAB>URL<TAB>источник<TAB>текст
```

Старый двухколоночный формат `заголовок<TAB>текст` также поддерживается.

## Поиск из терминала

```bash
echo "машинное обучение" | ./lab3 search \
  --raw results/idx_raw \
  --stem results/idx_stem \
  --mode mixed
```

В каждой строке результата выводятся ранг, `doc_id`, оценка BM25, источник,
заголовок и URL.

Режимы:

- `raw` — совпадение точных словоформ;
- `stem` — поиск по основам слов;
- `mixed` — поиск по основам с дополнительным бонусом за точную словоформу.

## Веб-интерфейс

```bash
./lab3 serve \
  --raw results/idx_raw \
  --stem results/idx_stem \
  --mode mixed \
  --port 8080
```

Открыть в браузере: `http://127.0.0.1:8080/`.

Для остановки сервера нажмите `Ctrl+C`.

## Ручной запуск отдельных этапов

```bash
python3 tools/prepare_corpus.py \
  ../DZ_1/corpus.jsonl.gz results/corpus.tsv

./lab3 stats --corpus results/corpus.tsv --zipf results/zipf

mkdir -p results/idx_raw results/idx_stem
./lab3 build --corpus results/corpus.tsv --out results/idx_raw --stem 0
./lab3 build --corpus results/corpus.tsv --out results/idx_stem --stem 1
```

Для подготовки только первых 10 000 документов добавьте `--limit 10000` к
команде `prepare_corpus.py`.

## Оценка качества поиска

Файл запросов имеет формат `qid<TAB>запрос`, а файл оценок —
`qid<TAB>docid<TAB>grade`, где `grade` находится в диапазоне 0–3.

```bash
./lab3 pool --queries my_queries.tsv \
  --raw results/idx_raw --stem results/idx_stem > pool.tsv

./lab3 eval --queries my_queries.tsv --qrels my_qrels.tsv \
  --raw results/idx_raw --stem results/idx_stem
```

Для автоматического выполнения оценки в общем сценарии:

```bash
CORPUS=../DZ_1/corpus.jsonl.gz \
QUERIES=my_queries.tsv \
QRELS=my_qrels.tsv \
scripts/run_all.sh
```

## Очистка

Удалить только собранные исполняемые файлы:

```bash
make clean
```

Большие результаты удаляются отдельно:

```bash
rm -rf results/corpus.tsv results/idx_raw results/idx_stem
```

