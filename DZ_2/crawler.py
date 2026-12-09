import sys
import time
import signal
import hashlib
from urllib.parse import urlparse, urlunparse, urljoin
from urllib.robotparser import RobotFileParser
import yaml
import requests
from bs4 import BeautifulSoup
from pymongo import MongoClient, ASCENDING


def load_config(config_path):
    """Читает YAML-конфигурацию"""
    with open(config_path, "r", encoding="utf-8") as file:
        return yaml.safe_load(file)


def normalize_url(url):
    """
    Нормализует URL:
    - приводит схему и домен к нижнему регистру;
    - отсекает якоря (#);
    - убирает дефолтные порты (:80, :443);
    - схлопывает лишние слэши в пути.
    """
    if not url:
        return None
    try:
        parsed = urlparse(url.strip())
        if parsed.scheme.lower() not in ("http", "https"):
            return None
        if not parsed.netloc:
            return None

        scheme = parsed.scheme.lower()
        netloc = parsed.netloc.lower()

        # Удаление стандартных портов
        if scheme == "http" and netloc.endswith(":80"):
            netloc = netloc[:-3]
        elif scheme == "https" and netloc.endswith(":443"):
            netloc = netloc[:-4]

        # Нормализация пути
        path = parsed.path or "/"
        while "//" in path:
            path = path.replace("//", "/")

        return urlunparse((scheme, netloc, path, parsed.params, parsed.query, ""))
    except Exception:
        return None


class SearchRobot:
    def __init__(self, config):
        self.config = config
        self.delay = float(config["logic"]["delay"])
        self.user_agent = config["logic"]["user_agent"]
        self.source_name = config["logic"]["source_name"]
        self.max_urls = int(config["logic"]["max_urls"])
        self.recrawl_interval = int(config["logic"].get("recrawl_interval", 86400))
        self.timeout = int(config["logic"].get("request_timeout", 10))

        # Флаг для graceful shutdown при получении SIGINT / SIGTERM
        self.stop_requested = False
        signal.signal(signal.SIGINT, self._handle_signal)
        signal.signal(signal.SIGTERM, self._handle_signal)

        # Подключение к MongoDB
        self.client = MongoClient(config["db"]["host"], config["db"]["port"])
        self.db = self.client[config["db"]["name"]]

        self.documents = self.db["documents"]
        self.queue = self.db["url_queue"]

        # Создаем индексы
        self.documents.create_index([("url", ASCENDING)], unique=True)
        self.documents.create_index([("unix_timestamp", ASCENDING)])
        self.queue.create_index([("url", ASCENDING)], unique=True)
        self.queue.create_index([("status", ASCENDING)])

        # Кэш robots.txt: host -> RobotFileParser
        self.robots_cache = {}

    def _handle_signal(self, signum, frame):
        print("\n[Сигнал остановки] Робот корректно завершает текущий шаг...")
        self.stop_requested = True

    def recover_interrupted_tasks(self):
        """
        Восстановление после сбоя: возвращает зависшие ссылки со статусом
        'processing' обратно в 'pending'.
        """
        result = self.queue.update_many(
            {"status": "processing"},
            {"$set": {"status": "pending"}}
        )
        if result.modified_count > 0:
            print(f"[Init] Восстановлено {result.modified_count} прерванных страниц (processing -> pending).")

    def queue_expired_documents(self):
        """
        Ищет документы, у которых истек recrawl_interval, и добавляет их в очередь
        на повторную проверку изменений.
        """
        cutoff = int(time.time()) - self.recrawl_interval
        expired_docs = self.documents.find({"unix_timestamp": {"$lt": cutoff}})
        requeued = 0

        for doc in expired_docs:
            url = doc["url"]
            # Если ссылки нет в очереди или она уже 'done'/'failed', возвращаем в 'pending'
            res = self.queue.update_one(
                {"url": url, "status": {"$in": ["done", "failed"]}},
                {"$set": {"status": "pending"}}
            )
            if res.modified_count > 0:
                requeued += 1

        if requeued > 0:
            print(f"[Recrawl] Поставлено на переобкачку устаревших документов: {requeued}.")

    def init_seeds(self):
        """Инициализация очереди ссылками из seeds, если база пуста"""
        self.recover_interrupted_tasks()
        self.queue_expired_documents()

        if self.queue.count_documents({}) == 0:
            print("[Init] Очередь пуста. Загружаем начальные seeds...")
            for url in self.config.get("seeds", []):
                norm_url = normalize_url(url)
                if norm_url:
                    self.queue.update_one(
                        {"url": norm_url},
                        {"$setOnInsert": {"url": norm_url, "status": "pending"}},
                        upsert=True
                    )
        else:
            pending = self.queue.count_documents({"status": "pending"})
            print(f"[Init] В очереди найдено {pending} ссылок со статусом 'pending'.")

    def get_robots_parser(self, url):
        """Загружает и кэширует robots.txt для домена"""
        parsed = urlparse(url)
        robots_url = f"{parsed.scheme}://{parsed.netloc}/robots.txt"

        if robots_url not in self.robots_cache:
            rp = RobotFileParser()
            rp.set_url(robots_url)
            try:
                resp = requests.get(robots_url, headers={"User-Agent": self.user_agent}, timeout=5)
                if resp.status_code == 200:
                    rp.parse(resp.text.splitlines())
                else:
                    rp.allow_all = True
            except Exception:
                rp.allow_all = True
            self.robots_cache[robots_url] = rp

        return self.robots_cache[robots_url]

    def is_allowed(self, url):
        """Проверка разрешений обхода в robots.txt"""
        rp = self.get_robots_parser(url)
        return rp.can_fetch(self.user_agent, url)

    def get_effective_delay(self, url):
        """Учитывает директиву Crawl-delay из robots.txt (слайды 40, 43 лекции)"""
        rp = self.get_robots_parser(url)
        crawl_delay = rp.crawl_delay(self.user_agent)
        if crawl_delay is not None:
            return max(self.delay, float(crawl_delay))
        return self.delay

    def extract_links(self, html, base_url):
        """Извлекает ссылки и сохраняет новые в очередь"""
        soup = BeautifulSoup(html, "html.parser")
        new_links = 0
        for tag in soup.find_all("a", href=True):
            raw_href = tag["href"].strip()
            if raw_href.startswith(("javascript:", "mailto:", "tel:")):
                continue

            absolute_url = urljoin(base_url, raw_href)
            norm_url = normalize_url(absolute_url)

            if norm_url:
                # Вставляем только если URL еще не существует в очереди
                res = self.queue.update_one(
                    {"url": norm_url},
                    {"$setOnInsert": {"url": norm_url, "status": "pending"}},
                    upsert=True
                )
                if res.upserted_id is not None:
                    new_links += 1
        return new_links

    def crawl(self):
        self.init_seeds()
        crawled_count = 0

        while crawled_count < self.max_urls and not self.stop_requested:
            # Атомарно забираем документ из очереди
            item = self.queue.find_one_and_update(
                {"status": "pending"},
                {"$set": {"status": "processing"}}
            )

            if not item:
                print("[Завершение] В очереди больше нет документов для выкачки.")
                break

            url = item["url"]
            print(f"[{crawled_count + 1}/{self.max_urls}] Запрос: {url}")

            # 1. Проверка robots.txt
            if not self.is_allowed(url):
                print("  -> Запрещено в robots.txt. Пропускаем.")
                self.queue.update_one({"_id": item["_id"]}, {"$set": {"status": "done"}})
                continue

            # 2. Подготовка условного GET (If-Modified-Since / ETag)
            existing_doc = self.documents.find_one({"url": url})
            headers = {"User-Agent": self.user_agent}

            if existing_doc:
                if existing_doc.get("last_modified"):
                    headers["If-Modified-Since"] = existing_doc["last_modified"]
                if existing_doc.get("etag"):
                    headers["If-None-Match"] = existing_doc["etag"]

            # 3. Выполнение HTTP-запроса
            try:
                resp = requests.get(url, headers=headers, timeout=self.timeout)

                # Коррекция кодировки для исключения кракозябр (слайд 51 лекции)
                if resp.encoding is None or resp.encoding.lower() == "iso-8859-1":
                    resp.encoding = resp.apparent_encoding

                # Сценарий A: Документ не менялся (HTTP 304)
                if resp.status_code == 304:
                    print("  -> Документ не изменился (304 Not Modified). Обновляем время.")
                    self.documents.update_one(
                        {"url": url},
                        {"$set": {"unix_timestamp": int(time.time())}}
                    )
                    self.queue.update_one({"_id": item["_id"]}, {"$set": {"status": "done"}})
                    crawled_count += 1

                # Сценарий B: Документ успешно получен (HTTP 200)
                elif resp.status_code == 200:
                    raw_html = resp.text
                    content_hash = hashlib.md5(raw_html.encode("utf-8")).hexdigest()

                    # Проверяем, изменился ли контент (если это была переобкачка)
                    if existing_doc and existing_doc.get("content_hash") == content_hash:
                        print("  -> Хэш совпадает, контент не менялся. Обновляем время.")
                        self.documents.update_one(
                            {"url": url},
                            {"$set": {"unix_timestamp": int(time.time())}}
                        )
                    else:
                        doc_payload = {
                            "url": url,
                            "html": raw_html,
                            "source": self.source_name,
                            "unix_timestamp": int(time.time()),
                            "content_hash": content_hash,
                            "last_modified": resp.headers.get("Last-Modified", ""),
                            "etag": resp.headers.get("ETag", "")
                        }
                        self.documents.update_one({"url": url}, {"$set": doc_payload}, upsert=True)
                        print("  -> Сохранен сырой HTML в БД.")

                    # Извлечение новых ссылок в URL Frontier
                    added = self.extract_links(raw_html, url)
                    print(f"  -> Найдено и добавлено новых ссылок: {added}")

                    self.queue.update_one({"_id": item["_id"]}, {"$set": {"status": "done"}})
                    crawled_count += 1

                # Ошибки клиента/сервера (4xx, 5xx)
                else:
                    print(f"  -> Код ответа сервера: {resp.status_code}")
                    self.queue.update_one({"_id": item["_id"]}, {"$set": {"status": "failed"}})

            except Exception as ex:
                print(f"  -> Ошибка соединения ({ex}). Возвращаем ссылку в pending.")
                self.queue.update_one({"_id": item["_id"]}, {"$set": {"status": "pending"}})

            # Вежливость: динамическая задержка с учетом crawl-delay
            effective_delay = self.get_effective_delay(url)
            time.sleep(effective_delay)

        print(f"\nРабота завершена. Всего обработано документов: {crawled_count}.")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        print("Использование: python crawler.py <путь_к_config.yaml>")
        sys.exit(1)

    cfg = load_config(sys.argv[1])
    robot = SearchRobot(cfg)
    robot.crawl()