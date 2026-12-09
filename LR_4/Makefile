CXX      ?= g++
CXXFLAGS ?= -O2 -std=c++17 -Wall -Wextra -Wpedantic
BIN       = lr4
TESTBIN   = test_lr4

all: $(BIN) $(TESTBIN)

$(BIN): src/main.cpp src/*.h
	$(CXX) $(CXXFLAGS) -o $@ src/main.cpp

$(TESTBIN): tests/test_main.cpp tests/unittest.h src/*.h
	$(CXX) $(CXXFLAGS) -Isrc -DLR4_BIN='"./$(BIN)"' -o $@ tests/test_main.cpp

test: all
	./$(TESTBIN)

clean:
	rm -f $(BIN) $(TESTBIN)
	rm -rf build_tmp

.PHONY: all test clean
