CXX      ?= g++
CXXFLAGS ?= -O2 -std=c++17 -Wall -Wextra -Wpedantic
BIN       = lr11
TESTBIN   = test_lr11

all: $(BIN) $(TESTBIN)

$(BIN): src/main.cpp src/*.h
	$(CXX) $(CXXFLAGS) -o $@ src/main.cpp

$(TESTBIN): tests/test_main.cpp tests/unittest.h src/*.h
	$(CXX) $(CXXFLAGS) -Isrc -DLR11_BIN='"./$(BIN)"' -o $@ tests/test_main.cpp

test: all
	./$(TESTBIN)

sanitize:
	$(CXX) -O1 -g -std=c++17 -Wall -Wextra -Wpedantic -fsanitize=undefined -fno-omit-frame-pointer -Isrc -DLR11_BIN='"./$(BIN)"' -o $(TESTBIN)_san tests/test_main.cpp
	./$(TESTBIN)_san
	rm -f $(TESTBIN)_san

clean:
	rm -f $(BIN) $(TESTBIN) $(TESTBIN)_san test-results.tmp
	rm -rf results/compressed_vb results/compressed_gamma results/full_vb results/full_gamma

.PHONY: all test sanitize clean
