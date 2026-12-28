CXX ?= c++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror
CPPFLAGS += -Iinclude -I../dol/include
BUILD := build

.PHONY: all test clean
all: $(BUILD)/guest_function_hooks_test $(BUILD)/ppc_analyze $(BUILD)/ppc_recompile $(BUILD)/armv6k_codegen_test $(BUILD)/translated_blocks_test $(BUILD)/recompiler_test $(BUILD)/scalar_fp_runtime_test $(BUILD)/paired_single_runtime_test $(BUILD)/integer_runtime_test $(BUILD)/exception_runtime_test

test: $(BUILD)/guest_function_hooks_test $(BUILD)/ppc_control_flow_test $(BUILD)/ppc_ir_test $(BUILD)/armv6k_codegen_test $(BUILD)/translated_blocks_test $(BUILD)/recompiler_test $(BUILD)/scalar_fp_runtime_test $(BUILD)/paired_single_runtime_test $(BUILD)/integer_runtime_test $(BUILD)/exception_runtime_test
	./$(BUILD)/guest_function_hooks_test
	./$(BUILD)/ppc_control_flow_test
	./$(BUILD)/ppc_ir_test
	./$(BUILD)/armv6k_codegen_test
	./$(BUILD)/translated_blocks_test
	./$(BUILD)/recompiler_test
	./$(BUILD)/scalar_fp_runtime_test
	./$(BUILD)/paired_single_runtime_test
	./$(BUILD)/integer_runtime_test
	./$(BUILD)/exception_runtime_test

$(BUILD):
	mkdir -p $@

$(BUILD)/ppc_control_flow.o: src/ppc_control_flow.cpp include/double_rock/ppc_control_flow.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/dol_image.o: ../dol/src/dol_image.cpp ../dol/include/double_rock/dol_image.hpp | $(BUILD)
	$(CXX) -I../dol/include $(CXXFLAGS) -c $< -o $@

$(BUILD)/ppc_analyze: src/ppc_analyze.cpp $(BUILD)/ppc_control_flow.o $(BUILD)/dol_image.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ -o $@

$(BUILD)/ppc_control_flow_test: tests/ppc_control_flow_test.cpp $(BUILD)/ppc_control_flow.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ -o $@

$(BUILD)/ppc_ir.o: src/ppc_ir.cpp include/double_rock/ppc_ir.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/ppc_ir_test: tests/ppc_ir_test.cpp $(BUILD)/ppc_ir.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ -o $@

$(BUILD)/armv6k_codegen.o: src/armv6k_codegen.cpp include/double_rock/armv6k_codegen.hpp include/double_rock/ppc_ir.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/armv6k_codegen_test: tests/armv6k_codegen_test.cpp $(BUILD)/armv6k_codegen.o $(BUILD)/ppc_ir.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ -o $@

$(BUILD)/guest_function_hooks.o: src/guest_function_hooks.cpp include/double_rock/guest_function_hooks.hpp include/double_rock/armv6k_codegen.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/guest_function_hooks_test: tests/guest_function_hooks_test.cpp $(BUILD)/guest_function_hooks.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ -o $@

$(BUILD)/translated_blocks.o: src/translated_blocks.cpp include/double_rock/translated_blocks.hpp include/double_rock/guest_function_hooks.hpp include/double_rock/armv6k_codegen.hpp include/double_rock/ppc_ir.hpp $(BUILD)/guest_function_hooks.o | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/translated_blocks_test: tests/translated_blocks_test.cpp $(BUILD)/translated_blocks.o $(BUILD)/guest_function_hooks.o $(BUILD)/armv6k_codegen.o $(BUILD)/ppc_ir.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ -o $@

$(BUILD)/recompiler.o: src/recompiler.cpp include/double_rock/recompiler.hpp include/double_rock/ppc_control_flow.hpp include/double_rock/armv6k_codegen.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/ppc_recompile: src/ppc_recompile.cpp $(BUILD)/recompiler.o $(BUILD)/ppc_control_flow.o $(BUILD)/armv6k_codegen.o $(BUILD)/ppc_ir.o $(BUILD)/dol_image.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ -o $@

$(BUILD)/recompiler_test: tests/recompiler_test.cpp $(BUILD)/recompiler.o $(BUILD)/ppc_control_flow.o $(BUILD)/armv6k_codegen.o $(BUILD)/ppc_ir.o $(BUILD)/dol_image.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ -o $@

$(BUILD)/scalar_fp_runtime.o: src/scalar_fp_runtime.cpp include/double_rock/scalar_fp_runtime.hpp include/double_rock/armv6k_codegen.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/scalar_fp_runtime_test: tests/scalar_fp_runtime_test.cpp $(BUILD)/scalar_fp_runtime.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ -o $@

$(BUILD)/paired_single_runtime.o: src/paired_single_runtime.cpp include/double_rock/paired_single_runtime.hpp include/double_rock/armv6k_codegen.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/paired_single_runtime_test: tests/paired_single_runtime_test.cpp $(BUILD)/paired_single_runtime.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ -o $@

$(BUILD)/integer_runtime.o: src/integer_runtime.cpp include/double_rock/integer_runtime.hpp include/double_rock/armv6k_codegen.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/integer_runtime_test: tests/integer_runtime_test.cpp $(BUILD)/integer_runtime.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ -o $@

$(BUILD)/exception_runtime.o: src/exception_runtime.cpp include/double_rock/exception_runtime.hpp include/double_rock/armv6k_codegen.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/exception_runtime_test: tests/exception_runtime_test.cpp $(BUILD)/exception_runtime.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ -o $@

clean:
	rm -rf $(BUILD)
