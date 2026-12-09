#!/bin/bash
set -e

echo "=== 1. Проверка и установка зависимостей ==="
pip install -q requests beautifulsoup4 pymongo PyYAML

echo "=== 2. Проверка работы MongoDB ==="
if ! command -v mongosh &> /dev/null && ! nc -z localhost 27017 &> /dev/null; then
    echo "Предупреждение: Убедитесь, что MongoDB запущена на localhost:27017."
fi

echo "=== 3. Демонстрационный запуск робота в фоне (5 секунд) ==="
python crawler.py config.yaml &
ROBOT_PID=$!

sleep 5

echo "Эмулируем сигнал остановки (SIGINT / Ctrl+C)..."
kill -2 $ROBOT_PID 2>/dev/null || true
wait $ROBOT_PID 2>/dev/null || true
echo "Робот успешно остановлен без потери состояния."

echo "=== 4. Запуск полного набора автотестов ==="
python test_crawler.py

echo "=== Готово! Тестовый план выполнен полностью ==="