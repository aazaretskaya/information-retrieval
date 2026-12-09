#!/usr/bin/env bash
set -euo pipefail

python3 -m unittest discover -s tests -v 2>&1 | tee test-results.txt
python3 prepare_sources.py
python3 build_corpus.py
python3 calculate_statistics.py
python3 validate_corpus.py
python3 generate_report.py

echo "Полный сценарий завершён успешно."
