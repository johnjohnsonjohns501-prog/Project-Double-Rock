CXX ?= c++
CXXFLAGS ?= -std=c++11 -O2 -Wall -Wextra -Wpedantic -Werror
PPC_CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror
CPPFLAGS += -Iinclude -I../../compiler/ppc/include
BUILD := build

.PHONY: all test clean
all: $(BUILD)/cnt_content_store_test $(BUILD)/cnt_content_probe $(BUILD)/cnt_guest_api_test $(BUILD)/cnt_u8_probe $(BUILD)/cnt_ppc_hook_bridge_test

test: $(BUILD)/cnt_content_store_test $(BUILD)/cnt_content_probe $(BUILD)/cnt_guest_api_test $(BUILD)/cnt_u8_probe $(BUILD)/cnt_ppc_hook_bridge_test
	./$(BUILD)/cnt_content_store_test
	./$(BUILD)/cnt_guest_api_test
	./$(BUILD)/cnt_ppc_hook_bridge_test

$(BUILD):
	mkdir -p $@

$(BUILD)/cnt_content_store.o: src/cnt_content_store.cpp include/double_rock/cnt_content_store.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/cnt_content_store_test: tests/cnt_content_store_test.cpp $(BUILD)/cnt_content_store.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ -o $@

$(BUILD)/cnt_content_probe: src/cnt_content_probe.cpp $(BUILD)/cnt_content_store.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ -o $@

clean:
	rm -rf $(BUILD)

$(BUILD)/u8_archive.o: src/u8_archive.cpp include/double_rock/u8_archive.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/cnt_guest_api.o: src/cnt_guest_api.cpp include/double_rock/cnt_guest_api.hpp include/double_rock/u8_archive.hpp include/double_rock/cnt_content_store.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/cnt_guest_api_test: tests/cnt_guest_api_test.cpp $(BUILD)/cnt_guest_api.o $(BUILD)/u8_archive.o $(BUILD)/cnt_content_store.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ -o $@

$(BUILD)/cnt_u8_probe: src/cnt_u8_probe.cpp $(BUILD)/u8_archive.o $(BUILD)/cnt_content_store.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ -o $@

$(BUILD)/cnt_ppc_hook_bridge.o: src/cnt_ppc_hook_bridge.cpp include/double_rock/cnt_ppc_hook_bridge.hpp include/double_rock/cnt_guest_api.hpp ../../compiler/ppc/include/double_rock/guest_function_hooks.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(PPC_CXXFLAGS) -c $< -o $@

$(BUILD)/guest_function_hooks.o: ../../compiler/ppc/src/guest_function_hooks.cpp ../../compiler/ppc/include/double_rock/guest_function_hooks.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(PPC_CXXFLAGS) -c $< -o $@

$(BUILD)/cnt_ppc_hook_bridge_test: tests/cnt_ppc_hook_bridge_test.cpp $(BUILD)/cnt_ppc_hook_bridge.o $(BUILD)/guest_function_hooks.o $(BUILD)/cnt_guest_api.o $(BUILD)/u8_archive.o $(BUILD)/cnt_content_store.o
	$(CXX) $(CPPFLAGS) $(PPC_CXXFLAGS) $^ -o $@
