.PHONY: all test prepare corpus statistics validate report clean-generated

all: test prepare corpus statistics validate report

test:
	python3 -m unittest discover -s tests -v 2>&1 | tee test-results.txt

prepare:
	python3 prepare_sources.py

corpus:
	python3 build_corpus.py

statistics:
	python3 calculate_statistics.py

validate:
	python3 validate_corpus.py

report:
	python3 generate_report.py

clean-generated:
	rm -f corpus.jsonl.gz statistics.json REPORT.md REPORT.pdf test-results.txt
