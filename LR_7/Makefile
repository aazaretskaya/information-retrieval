CXX      ?= g++
CXXFLAGS ?= -O2 -std=c++17 -Wall -Wextra -Wpedantic
BIN       = lr7
TESTBIN   = test_lr7

all: $(BIN) $(TESTBIN)

$(BIN): src/main.cpp src/*.h
	$(CXX) $(CXXFLAGS) -o $@ src/main.cpp

$(TESTBIN): tests/test_main.cpp tests/unittest.h src/*.h
	$(CXX) $(CXXFLAGS) -Isrc -DLR7_BIN='"./$(BIN)"' -o $@ tests/test_main.cpp

test: all
	./$(TESTBIN)

clean:
	rm -f $(BIN) $(TESTBIN)

.PHONY: all test clean
