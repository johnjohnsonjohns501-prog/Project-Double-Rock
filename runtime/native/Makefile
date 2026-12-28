CXX ?= c++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror
CPPFLAGS += -Iinclude -I../cnt/include -I../ios/include -I../gx/include -I../audio/include -I../../compiler/dol/include -I../../compiler/memory/include -I../../compiler/ppc/include
BUILD := build

DOL_OBJ := $(BUILD)/dol_image.o
MEMORY_OBJS := $(BUILD)/guest_memory.o $(BUILD)/ppc_memory_bridge.o
PPC_OBJS := $(BUILD)/ppc_control_flow.o $(BUILD)/ppc_ir.o \
	$(BUILD)/armv6k_codegen.o $(BUILD)/recompiler.o \
	$(BUILD)/translated_blocks.o $(BUILD)/guest_function_hooks.o \
	$(BUILD)/scalar_fp_runtime.o $(BUILD)/paired_single_runtime.o \
	$(BUILD)/integer_runtime.o $(BUILD)/exception_runtime.o
CNT_OBJS := $(BUILD)/cnt_content_store.o $(BUILD)/u8_archive.o \
	$(BUILD)/cnt_guest_api.o $(BUILD)/cnt_ppc_hook_bridge.o
IOS_OBJS := $(BUILD)/ios_server.o $(BUILD)/ios_devices.o
GX_OBJS := $(BUILD)/gx_fifo.o $(BUILD)/gx_vertex.o $(BUILD)/gx_texture.o $(BUILD)/gx_stream_scanner.o $(BUILD)/gx_pipeline.o $(BUILD)/gx_display.o $(BUILD)/gx_bp_state.o $(BUILD)/gx_fragment_pipeline.o $(BUILD)/gx_efb.o
AUDIO_OBJS := $(BUILD)/wii_audio_dma.o $(BUILD)/ndsp_pcm_output.o $(BUILD)/wii_dsp_ax_hle.o
NATIVE_OBJS := $(BUILD)/native_runtime.o $(BUILD)/mega_coop.o $(BUILD)/new3ds_executable_arena.o
ALL_OBJS := $(DOL_OBJ) $(MEMORY_OBJS) $(PPC_OBJS) $(CNT_OBJS) $(IOS_OBJS) $(GX_OBJS) $(AUDIO_OBJS) $(NATIVE_OBJS)

.PHONY: all test test-mm9 test-mm9-qemu test-arena test-input clean
all: $(BUILD)/native_runtime_test $(BUILD)/mm9_native_bootstrap_probe $(BUILD)/new3ds_executable_arena_test

test: $(BUILD)/native_runtime_test $(BUILD)/new3ds_executable_arena_test $(BUILD)/new3ds_input_test $(BUILD)/mega_coop_test
	./$(BUILD)/mega_coop_test
	./$(BUILD)/native_runtime_test
	./$(BUILD)/new3ds_executable_arena_test
	./$(BUILD)/new3ds_input_test

test-arena: $(BUILD)/new3ds_executable_arena_test
	./$(BUILD)/new3ds_executable_arena_test

test-mm9: $(BUILD)/mm9_native_bootstrap_probe
	./$(BUILD)/mm9_native_bootstrap_probe ../../game/base/mm9-game.dol

# 32-bit ARM/QEMU probe: compile the immutable AOT image and execute guest blocks.
test-mm9-qemu:
	../../scripts/run_mm9_qemu_probe.sh

$(BUILD):
	mkdir -p $@

$(BUILD)/dol_image.o: ../../compiler/dol/src/dol_image.cpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/guest_memory.o: ../../compiler/memory/src/guest_memory.cpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/ppc_memory_bridge.o: ../../compiler/memory/src/ppc_memory_bridge.cpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/ppc_control_flow.o: ../../compiler/ppc/src/ppc_control_flow.cpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/ppc_ir.o: ../../compiler/ppc/src/ppc_ir.cpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/armv6k_codegen.o: ../../compiler/ppc/src/armv6k_codegen.cpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/recompiler.o: ../../compiler/ppc/src/recompiler.cpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/translated_blocks.o: ../../compiler/ppc/src/translated_blocks.cpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/guest_function_hooks.o: ../../compiler/ppc/src/guest_function_hooks.cpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/scalar_fp_runtime.o: ../../compiler/ppc/src/scalar_fp_runtime.cpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/paired_single_runtime.o: ../../compiler/ppc/src/paired_single_runtime.cpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/integer_runtime.o: ../../compiler/ppc/src/integer_runtime.cpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/exception_runtime.o: ../../compiler/ppc/src/exception_runtime.cpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/cnt_content_store.o: ../cnt/src/cnt_content_store.cpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/u8_archive.o: ../cnt/src/u8_archive.cpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/cnt_guest_api.o: ../cnt/src/cnt_guest_api.cpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/cnt_ppc_hook_bridge.o: ../cnt/src/cnt_ppc_hook_bridge.cpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/ios_server.o: ../ios/src/ios_server.cpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/ios_devices.o: ../ios/src/ios_devices.cpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/gx_fifo.o: ../gx/src/gx_fifo.cpp ../gx/include/double_rock/gx_fifo.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/gx_vertex.o: ../gx/src/gx_vertex.cpp ../gx/include/double_rock/gx_vertex.hpp ../gx/include/double_rock/gx_fifo.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/gx_stream_scanner.o: ../gx/src/gx_stream_scanner.cpp ../gx/include/double_rock/gx_stream_scanner.hpp ../gx/include/double_rock/gx_fifo.hpp ../gx/include/double_rock/gx_texture.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/gx_texture.o: ../gx/src/gx_texture.cpp ../gx/include/double_rock/gx_texture.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/gx_pipeline.o: ../gx/src/gx_pipeline.cpp ../gx/include/double_rock/gx_pipeline.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/gx_display.o: ../gx/src/gx_display.cpp ../gx/include/double_rock/gx_display.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -I../gx/include -c $< -o $@
$(BUILD)/gx_bp_state.o: ../gx/src/gx_bp_state.cpp ../gx/include/double_rock/gx_bp_state.hpp ../gx/include/double_rock/gx_fifo.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -I../gx/include -c $< -o $@
$(BUILD)/wii_audio_dma.o: ../audio/src/wii_audio_dma.cpp ../audio/include/double_rock/wii_audio_dma.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/ndsp_pcm_output.o: ../audio/src/ndsp_pcm_output.cpp ../audio/include/double_rock/ndsp_pcm_output.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/wii_dsp_ax_hle.o: ../audio/src/wii_dsp_ax_hle.cpp ../audio/include/double_rock/wii_dsp_ax_hle.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/mega_coop.o: src/mega_coop.cpp include/double_rock/mega_coop.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/native_runtime.o: src/native_runtime.cpp include/double_rock/native_runtime.hpp ../../compiler/ppc/include/double_rock/recompiler.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/new3ds_executable_arena.o: src/new3ds_executable_arena.cpp include/double_rock/new3ds_executable_arena.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/native_runtime_test: tests/native_runtime_test.cpp $(ALL_OBJS)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ -o $@
$(BUILD)/mm9_native_bootstrap_probe: tests/mm9_native_bootstrap_probe.cpp $(ALL_OBJS)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ -o $@
$(BUILD)/new3ds_executable_arena_test: tests/new3ds_executable_arena_test.cpp $(BUILD)/new3ds_executable_arena.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ -o $@

clean:
	rm -rf $(BUILD)

$(BUILD)/gx_efb.o: ../gx/src/gx_efb.cpp ../gx/include/double_rock/gx_efb.hpp ../gx/include/double_rock/gx_pipeline.hpp ../gx/include/double_rock/gx_vertex.hpp ../gx/include/double_rock/gx_fragment_pipeline.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/gx_fragment_pipeline.o: ../gx/src/gx_fragment_pipeline.cpp ../gx/include/double_rock/gx_fragment_pipeline.hpp ../gx/include/double_rock/gx_bp_state.hpp ../gx/include/double_rock/gx_texture.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/mega_coop_test: tests/mega_coop_test.cpp $(ALL_OBJS) | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $< $(ALL_OBJS) $(LDFLAGS) -o $@

$(BUILD)/new3ds_input_test: tests/new3ds_input_test.cpp include/double_rock/new3ds_input.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $< -o $@

test-input: $(BUILD)/new3ds_input_test
	./$(BUILD)/new3ds_input_test

# Headers count too: an object made with an older one disagrees about the layouts in it.
$(ALL_OBJS): $(wildcard include/double_rock/*.hpp ../*/include/double_rock/*.hpp ../../compiler/*/include/double_rock/*.hpp)
