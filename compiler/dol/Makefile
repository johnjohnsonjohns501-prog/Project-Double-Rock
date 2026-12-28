CXX ?= c++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror
CPPFLAGS += -Iinclude
BUILD := build

.PHONY: all test clean
all: $(BUILD)/dol_inspect

test: $(BUILD)/dol_parser_test
	./$(BUILD)/dol_parser_test

$(BUILD):
	mkdir -p $@

$(BUILD)/dol_image.o: src/dol_image.cpp include/double_rock/dol_image.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/dol_inspect: src/dol_inspect.cpp $(BUILD)/dol_image.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ -o $@

$(BUILD)/dol_parser_test: tests/dol_parser_test.cpp $(BUILD)/dol_image.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ -o $@

clean:
	rm -rf $(BUILD)
