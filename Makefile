CXX := g++
CXXFLAGS := -std=c++20 -O2 -Wall -Wextra -Iinclude

LIB_SRCS := src/parser.cpp src/drain.cpp src/anomaly.cpp
LIB_OBJS := $(patsubst src/%.cpp,build/%.o,$(LIB_SRCS))
MAIN_OBJ := build/main.o
TEST_OBJ := build/test_logdrain.o

BIN := build/logdrain
TEST_BIN := build/test_logdrain

.PHONY: all test clean

all: $(BIN)

build:
	@mkdir -p build

build/%.o: src/%.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build/test_logdrain.o: tests/test_logdrain.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(BIN): $(LIB_OBJS) $(MAIN_OBJ)
	$(CXX) $(CXXFLAGS) $^ -o $@

$(TEST_BIN): $(LIB_OBJS) $(TEST_OBJ)
	$(CXX) $(CXXFLAGS) $^ -o $@

test: $(BIN) $(TEST_BIN)
	./$(TEST_BIN)

clean:
	rm -rf build
