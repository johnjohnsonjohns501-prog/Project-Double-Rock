CXX ?= c++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror
CPPFLAGS += -Iinclude
BUILD := build

.PHONY: all test clean
all: $(BUILD)/gx_fifo_test $(BUILD)/gx_vertex_test $(BUILD)/gx_texture_test $(BUILD)/gx_pipeline_test $(BUILD)/gx_display_test $(BUILD)/gx_bp_state_test $(BUILD)/gx_efb_test $(BUILD)/gx_fragment_pipeline_test $(BUILD)/gx_stream_scanner_test $(BUILD)/gx_pass_test

test: $(BUILD)/gx_fifo_test $(BUILD)/gx_vertex_test $(BUILD)/gx_texture_test $(BUILD)/gx_pipeline_test $(BUILD)/gx_display_test $(BUILD)/gx_bp_state_test $(BUILD)/gx_efb_test $(BUILD)/gx_fragment_pipeline_test $(BUILD)/gx_stream_scanner_test $(BUILD)/gx_pass_test
	./$(BUILD)/gx_fifo_test
	./$(BUILD)/gx_vertex_test
	./$(BUILD)/gx_texture_test
	./$(BUILD)/gx_pipeline_test
	./$(BUILD)/gx_display_test
	./$(BUILD)/gx_bp_state_test
	./$(BUILD)/gx_efb_test
	./$(BUILD)/gx_fragment_pipeline_test
	./$(BUILD)/gx_stream_scanner_test
	./$(BUILD)/gx_pass_test

$(BUILD):
	mkdir -p $@

$(BUILD)/gx_fifo.o: src/gx_fifo.cpp include/double_rock/gx_fifo.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/gx_fifo_test: tests/gx_fifo_test.cpp $(BUILD)/gx_fifo.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ -o $@

$(BUILD)/gx_vertex.o: src/gx_vertex.cpp include/double_rock/gx_vertex.hpp include/double_rock/gx_fifo.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/gx_vertex_test: tests/gx_vertex_test.cpp $(BUILD)/gx_vertex.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ -o $@

$(BUILD)/gx_texture.o: src/gx_texture.cpp include/double_rock/gx_texture.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/gx_texture_test: tests/gx_texture_test.cpp $(BUILD)/gx_texture.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ -o $@

$(BUILD)/gx_pipeline.o: src/gx_pipeline.cpp include/double_rock/gx_pipeline.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/gx_pipeline_test: tests/gx_pipeline_test.cpp $(BUILD)/gx_pipeline.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ -o $@

clean:
	rm -rf $(BUILD)

$(BUILD)/gx_display.o: src/gx_display.cpp include/double_rock/gx_display.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/gx_display_test: tests/gx_display_test.cpp $(BUILD)/gx_display.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ -o $@

$(BUILD)/gx_bp_state.o: src/gx_bp_state.cpp include/double_rock/gx_bp_state.hpp include/double_rock/gx_pipeline.hpp include/double_rock/gx_texture.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/gx_bp_state_test: tests/gx_bp_state_test.cpp $(BUILD)/gx_bp_state.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ -o $@

$(BUILD)/gx_efb.o: src/gx_efb.cpp include/double_rock/gx_efb.hpp include/double_rock/gx_pipeline.hpp include/double_rock/gx_vertex.hpp include/double_rock/gx_fragment_pipeline.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/gx_efb_test: tests/gx_efb_test.cpp $(BUILD)/gx_efb.o $(BUILD)/gx_display.o $(BUILD)/gx_pipeline.o $(BUILD)/gx_fragment_pipeline.o $(BUILD)/gx_bp_state.o $(BUILD)/gx_texture.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ -o $@

$(BUILD)/gx_fragment_pipeline.o: src/gx_fragment_pipeline.cpp include/double_rock/gx_fragment_pipeline.hpp include/double_rock/gx_bp_state.hpp include/double_rock/gx_texture.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/gx_fragment_pipeline_test: tests/gx_fragment_pipeline_test.cpp $(BUILD)/gx_fragment_pipeline.o $(BUILD)/gx_bp_state.o $(BUILD)/gx_texture.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ -o $@

$(BUILD)/gx_stream_scanner.o: src/gx_stream_scanner.cpp include/double_rock/gx_stream_scanner.hpp include/double_rock/gx_fifo.hpp include/double_rock/gx_texture.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/gx_stream_scanner_test: tests/gx_stream_scanner_test.cpp include/double_rock/gx_byte_ring.hpp $(BUILD)/gx_stream_scanner.o $(BUILD)/gx_fifo.o $(BUILD)/gx_texture.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -pthread $(filter-out %.hpp,$^) -o $@

$(BUILD)/gx_pass.o: src/gx_pass.cpp include/double_rock/gx_pass.hpp include/double_rock/gx_bp_state.hpp include/double_rock/gx_vertex.hpp include/double_rock/gx_texture.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/gx_pass_test: tests/gx_pass_test.cpp tests/gx_pass_reference.hpp $(BUILD)/gx_pass.o $(BUILD)/gx_vertex.o $(BUILD)/gx_bp_state.o $(BUILD)/gx_texture.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(filter-out %.hpp,$^) -o $@
