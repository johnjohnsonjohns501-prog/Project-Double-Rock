CXX ?= c++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror
CPPFLAGS += -I../dol/include -I../ppc/include -Iinclude
BUILD := build

.PHONY: all test clean
all: $(BUILD)/guest_memory_test $(BUILD)/ppc_memory_bridge_test

test: $(BUILD)/guest_memory_test $(BUILD)/ppc_memory_bridge_test
	./$(BUILD)/guest_memory_test
	./$(BUILD)/ppc_memory_bridge_test

$(BUILD):
	mkdir -p $@

$(BUILD)/dol_image.o: ../dol/src/dol_image.cpp ../dol/include/double_rock/dol_image.hpp | $(BUILD)
	$(CXX) -I../dol/include $(CXXFLAGS) -c $< -o $@

$(BUILD)/guest_memory.o: src/guest_memory.cpp include/double_rock/guest_memory.hpp ../dol/include/double_rock/dol_image.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/guest_memory_test: tests/guest_memory_test.cpp $(BUILD)/guest_memory.o $(BUILD)/dol_image.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -pthread $^ -o $@

$(BUILD)/ppc_memory_bridge.o: src/ppc_memory_bridge.cpp include/double_rock/ppc_memory_bridge.hpp include/double_rock/guest_memory.hpp ../ppc/include/double_rock/armv6k_codegen.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/paired_single_runtime.o: ../ppc/src/paired_single_runtime.cpp ../ppc/include/double_rock/paired_single_runtime.hpp ../ppc/include/double_rock/armv6k_codegen.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/scalar_fp_runtime.o: ../ppc/src/scalar_fp_runtime.cpp ../ppc/include/double_rock/scalar_fp_runtime.hpp ../ppc/include/double_rock/armv6k_codegen.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/ppc_memory_bridge_test: tests/ppc_memory_bridge_test.cpp $(BUILD)/ppc_memory_bridge.o $(BUILD)/guest_memory.o $(BUILD)/dol_image.o $(BUILD)/paired_single_runtime.o $(BUILD)/scalar_fp_runtime.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ -o $@

clean:
	rm -rf $(BUILD)
