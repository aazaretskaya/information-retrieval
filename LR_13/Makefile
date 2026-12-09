CXX      ?= g++
CXXFLAGS ?= -O2 -std=c++17 -Wall -Wextra -Wpedantic
BIN       = lr13
TESTBIN   = test_lr13

all: $(BIN) $(TESTBIN)

$(BIN): src/main.cpp src/*.h
	$(CXX) $(CXXFLAGS) -o $@ src/main.cpp

$(TESTBIN): tests/test_main.cpp tests/unittest.h src/*.h
	$(CXX) $(CXXFLAGS) -Isrc -DLR13_BIN='"./$(BIN)"' -o $@ tests/test_main.cpp

test: all
	./$(TESTBIN)

clean:
	rm -f $(BIN) $(TESTBIN)
	rm -rf results/sample_index

.PHONY: all test clean
