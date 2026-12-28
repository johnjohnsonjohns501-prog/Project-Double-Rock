CXX ?= c++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror
CPPFLAGS += -Iinclude -I../../compiler/memory/include -I../../compiler/dol/include
BUILD := build

.PHONY: all test clean
all: $(BUILD)/ios_server_test
test: $(BUILD)/ios_server_test
	./$(BUILD)/ios_server_test

$(BUILD):
	mkdir -p $@
$(BUILD)/dol_image.o: ../../compiler/dol/src/dol_image.cpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/guest_memory.o: ../../compiler/memory/src/guest_memory.cpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/ios_server.o: src/ios_server.cpp include/double_rock/ios_server.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/ios_devices.o: src/ios_devices.cpp include/double_rock/ios_devices.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/ios_server_test: tests/ios_server_test.cpp $(BUILD)/ios_server.o $(BUILD)/ios_devices.o $(BUILD)/guest_memory.o $(BUILD)/dol_image.o | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ -o $@
clean:
	rm -rf $(BUILD)
