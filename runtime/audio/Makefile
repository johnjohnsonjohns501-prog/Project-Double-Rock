CXX ?= c++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror
CPPFLAGS += -Iinclude -I../../compiler/memory/include -I../../compiler/dol/include
BUILD := build

.PHONY: all test clean
all: $(BUILD)/wii_audio_dma_test $(BUILD)/ndsp_pcm_output_test $(BUILD)/wii_dsp_ax_hle_test

test: $(BUILD)/wii_audio_dma_test $(BUILD)/ndsp_pcm_output_test $(BUILD)/wii_dsp_ax_hle_test
	./$(BUILD)/wii_audio_dma_test
	./$(BUILD)/ndsp_pcm_output_test
	./$(BUILD)/wii_dsp_ax_hle_test

$(BUILD):
	mkdir -p $@

$(BUILD)/wii_audio_dma.o: src/wii_audio_dma.cpp include/double_rock/wii_audio_dma.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/guest_memory.o: ../../compiler/memory/src/guest_memory.cpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/dol_image.o: ../../compiler/dol/src/dol_image.cpp | $(BUILD)
	$(CXX) -I../../compiler/dol/include $(CXXFLAGS) -c $< -o $@
$(BUILD)/wii_audio_dma_test: tests/wii_audio_dma_test.cpp $(BUILD)/wii_audio_dma.o $(BUILD)/guest_memory.o $(BUILD)/dol_image.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ -o $@
$(BUILD)/ndsp_pcm_output.o: src/ndsp_pcm_output.cpp include/double_rock/ndsp_pcm_output.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/ndsp_pcm_output_test: tests/ndsp_pcm_output_test.cpp $(BUILD)/ndsp_pcm_output.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ -o $@

$(BUILD)/wii_dsp_ax_hle.o: src/wii_dsp_ax_hle.cpp include/double_rock/wii_dsp_ax_hle.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/wii_dsp_ax_hle_test: tests/wii_dsp_ax_hle_test.cpp $(BUILD)/wii_dsp_ax_hle.o $(BUILD)/guest_memory.o $(BUILD)/dol_image.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ -o $@

clean:
	rm -rf $(BUILD)
