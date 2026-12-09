import time
from urllib.robotparser import RobotFileParser
from unittest.mock import patch, MagicMock
from pymongo import MongoClient
from crawler import normalize_url, load_config, SearchRobot


def get_test_config():
    """Создает конфиг с изолированной тестовой БД, чтобы не портить основную очередь"""
    config = load_config("config.yaml")
    config["db"]["name"] = "test_lab2_db"  # отдельная база для автотестов
    return config


def test_normalization():
    print("[Тест 1] Проверка правил нормализации URL...")
    cases = [
        ("HTTP://Example.COM:80/path/test.html?a=1#anchor", "http://example.com/path/test.html?a=1"),
        ("https://site.org:443//dir1//dir2/page", "https://site.org/dir1/dir2/page"),
        ("HTTP://site.org", "http://site.org/"),
    ]
    for raw, expected in cases:
        res = normalize_url(raw)
        assert res == expected, f"Провал: {raw} -> получено '{res}', ожидалось '{expected}'"
    print("  -> Успешно.")


def test_crash_recovery():
    print("[Тест 2] Проверка восстановления после сбоя (Resume / зависшие processing)...")
    config = get_test_config()
    client = MongoClient(config["db"]["host"], config["db"]["port"])
    db = client[config["db"]["name"]]

    test_url = "https://ru.wikipedia.org/wiki/Test_Crash"
    db["url_queue"].update_one(
        {"url": test_url},
        {"$set": {"url": test_url, "status": "processing"}},
        upsert=True
    )

    robot = SearchRobot(config)
    robot.recover_interrupted_tasks()

    doc = db["url_queue"].find_one({"url": test_url})
    assert doc["status"] == "pending", "Ошибка: статус processing не был сброшен в pending!"
    print("  -> Успешно. Зависшие задачи возвращены в очередь.")


def test_recrawl_queueing():
    print("[Тест 3] Проверка постановки устаревших документов на повторный обход...")
    config = get_test_config()
    client = MongoClient(config["db"]["host"], config["db"]["port"])
    db = client[config["db"]["name"]]

    test_url = "https://ru.wikipedia.org/wiki/Test_Old_Doc"
    two_days_ago = int(time.time()) - 172800

    db["documents"].update_one(
        {"url": test_url},
        {"$set": {
            "url": test_url,
            "html": "<html>Old</html>",
            "source": "Wikipedia",
            "unix_timestamp": two_days_ago,
            "content_hash": "dummy_hash"
        }},
        upsert=True
    )
    db["url_queue"].update_one(
        {"url": test_url},
        {"$set": {"url": test_url, "status": "done"}},
        upsert=True
    )

    robot = SearchRobot(config)
    robot.queue_expired_documents()

    queue_item = db["url_queue"].find_one({"url": test_url})
    assert queue_item["status"] == "pending", "Ошибка: устаревший документ не встал в pending!"
    print("  -> Успешно. Устаревший документ поставлен в очередь на переобкачку.")


def test_conditional_get_304():
    print("[Тест 4] Проверка логики HTTP 304 Not Modified...")
    config = get_test_config()
    config["logic"]["max_urls"] = 1
    robot = SearchRobot(config)

    test_url = "https://ru.wikipedia.org/wiki/Conditional_Test"
    old_time = int(time.time()) - 500

    robot.documents.update_one(
        {"url": test_url},
        {"$set": {
            "url": test_url,
            "html": "<html>Permanent Content</html>",
            "source": "Wikipedia",
            "unix_timestamp": old_time,
            "last_modified": "Mon, 01 Jan 2024 00:00:00 GMT"
        }},
        upsert=True
    )
    robot.queue.delete_many({})
    robot.queue.insert_one({"url": test_url, "status": "pending"})

    mock_resp = MagicMock()
    mock_resp.status_code = 304

    with patch("requests.get", return_value=mock_resp):
        with patch.object(robot, "is_allowed", return_value=True):
            robot.crawl()

    updated = robot.documents.find_one({"url": test_url})
    assert updated["html"] == "<html>Permanent Content</html>", "HTML не должен был измениться!"
    assert updated["unix_timestamp"] > old_time, "Время unix_timestamp должно было обновиться!"
    print("  -> Успешно. Код 304 корректно обработан.")


def test_robots_respect():
    print("[Тест 5] Проверка соблюдения robots.txt...")
    config = get_test_config()
    robot = SearchRobot(config)

    mock_parser = RobotFileParser()
    mock_parser.parse([
        "User-agent: *",
        "Disallow: /secret_page",
        "Crawl-delay: 5"
    ])

    with patch.object(robot, "get_robots_parser", return_value=mock_parser):
        allowed = robot.is_allowed("https://site.org/open")
        forbidden = robot.is_allowed("https://site.org/secret_page")
        delay = robot.get_effective_delay("https://site.org/open")

        assert allowed is True, "Разрешенная страница отклонена!"
        assert forbidden is False, "Запрещенная страница пропущена!"
        assert delay == 5.0, f"Ожидалась задержка Crawl-delay 5.0, получено {delay}"

    print("  -> Успешно. Правила Disallow и Crawl-delay работают.")


def run_all_tests():
    print("========================================")
    print("      ЗАПУСК АВТОТЕСТОВ РОБОТА          ")
    print("========================================")
    test_normalization()
    test_crash_recovery()
    test_recrawl_queueing()
    test_conditional_get_304()
    test_robots_respect()

    # Очищаем временную тестовую БД
    client = MongoClient("localhost", 27017)
    client.drop_database("test_lab2_db")

    print("\n[OK] ВСЕ ТЕСТЫ УСПЕШНО ПРОЙДЕНЫ!")


if __name__ == "__main__":
    run_all_tests()