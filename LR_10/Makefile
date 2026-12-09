CXX      ?= g++
CXXFLAGS ?= -O2 -std=c++17 -Wall -Wextra -Wpedantic
BIN       = lr10
TESTBIN   = test_lr10

all: $(BIN) $(TESTBIN)

$(BIN): src/main.cpp src/*.h
	$(CXX) $(CXXFLAGS) -o $@ src/main.cpp

$(TESTBIN): tests/test_main.cpp tests/unittest.h src/*.h
	$(CXX) $(CXXFLAGS) -Isrc -DLR10_BIN='"./$(BIN)"' -o $@ tests/test_main.cpp

test: all
	./$(TESTBIN)

sanitizers:
	$(CXX) -O1 -g -std=c++17 -Wall -Wextra -Wpedantic -fsanitize=undefined \
		-fno-omit-frame-pointer -Isrc -DLR10_BIN='"./$(BIN)"' -o test_lr10_san tests/test_main.cpp
	UBSAN_OPTIONS=halt_on_error=1 ./test_lr10_san

clean:
	rm -f $(BIN) $(TESTBIN) test_lr10_san
	rm -rf results/sample_index

.PHONY: all test sanitizers clean
