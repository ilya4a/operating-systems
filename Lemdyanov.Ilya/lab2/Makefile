PYTHON ?= python3

.PHONY: all test
all:
	./build.sh

test: all
	$(PYTHON) -B -m unittest discover -s tests -v
