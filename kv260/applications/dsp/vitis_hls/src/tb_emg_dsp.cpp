#include "emg_dsp.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

// This is TESTBENCH ONLY. The synthesized top_module never uses floating point.
static constexpr double INPUT_Q15 = 32768.0;
static constexpr double INPUT_RANGE_MV = 2.0;

static std::vector<std::string> split_csv(const std::string &line) {
    std::vector<std::string> fields;
    std::istringstream line_stream(line);
    std::string field;
    while (std::getline(line_stream, field, ',')) fields.push_back(field);
    return fields;
}

static int16_t float_to_fixed(double emg_mv) {
    if (!std::isfinite(emg_mv)) throw std::runtime_error("Non-finite input");
    // Exact convention from the existing fixed-point C tests.
    long quantized = std::lround((emg_mv / INPUT_RANGE_MV) * INPUT_Q15);
    if (quantized < INT16_MIN || quantized > INT16_MAX)
        throw std::runtime_error("Input outside signed int16 fixed-point range");
    return static_cast<int16_t>(quantized);
}

static double fixed_to_float(int16_t fixed) {
    return (static_cast<double>(fixed) / INPUT_Q15) * INPUT_RANGE_MV;
}

static uint32_t pack_channels(int16_t ch1, int16_t ch2) {
    return (static_cast<uint32_t>(static_cast<uint16_t>(ch2)) << 16)
         | static_cast<uint16_t>(ch1);
}

static int16_t unpack_signed16(uint32_t word, bool upper) {
    const uint32_t u = upper ? (word >> 16) : (word & 0xFFFFu);
    const int32_t signed_value = (u & 0x8000u) ? static_cast<int32_t>(u) - 65536 : static_cast<int32_t>(u);
    return static_cast<int16_t>(signed_value);
}

static axis_t axi_word(uint32_t data, bool last) {
    axis_t w;
    w.data = data;
    w.keep = 0xF;
    w.strb = 0xF;
    w.last = last ? 1 : 0;
    return w;
}

static uint32_t run_top(hls::stream<axis_t> &in, hls::stream<axis_t> &out) {
    top_module(in, out);   // Actual HLS design under test.
    if (out.empty()) throw std::runtime_error("Missing AXI output");
    axis_t result = out.read();
    if (!in.empty() || !out.empty() ||
        (uint32_t)result.keep != 0xF ||
        (uint32_t)result.strb != 0xF ||
        (uint32_t)result.last != 1)
        throw std::runtime_error("AXI framing/KEEP/STRB failure");
    return (uint32_t)result.data;
}

struct ErrorStats {
    size_t n = 0;
    double sum_abs = 0.0, sum_sq = 0.0, sum_signed = 0.0, max_abs = 0.0;
    void add(double e) {
        ++n;
        double a = std::fabs(e);
        sum_abs += a;
        sum_sq += e*e;
        sum_signed += e;
        if (a > max_abs) max_abs = a;
    }
    void print(const char *name) const {
        std::printf("%s: n=%zu  MAE=%.9g mV  RMSE=%.9g mV  Bias=%.9g mV  MaxAbs=%.9g mV\n",
            name, n, sum_abs/n, std::sqrt(sum_sq/n), sum_signed/n, max_abs);
    }
};

// ============================================================
// STAGE 1 EXPORT (added): exact AXI-Stream words seen by top_module.
// These files are the bit-exact stimulus and expected output for the
// Vivado RTL testbench. They are written only; no DSP value is changed.
// ============================================================

static void write_input_word(std::ofstream &f, size_t transaction, int beat, axis_t w) {
    char line[128];
    std::snprintf(line, sizeof(line), "%zu,%d,%08X,%X,%X,%u\n",
        transaction, beat,
        (unsigned)(uint32_t)w.data, (unsigned)(uint32_t)w.keep,
        (unsigned)(uint32_t)w.strb, (unsigned)(uint32_t)w.last);
    f << line;
}

// run_top() has already enforced keep==0xF, strb==0xF, last==1 on every output word.
static void write_output_word(std::ofstream &f, size_t transaction, uint32_t packed) {
    char line[128];
    std::snprintf(line, sizeof(line), "%zu,%08X,%d,%d,%X,%X,%u\n",
        transaction, packed,
        (int)unpack_signed16(packed, false), (int)unpack_signed16(packed, true),
        0xFU, 0xFU, 1U);
    f << line;
}

int main(int argc, char **argv) {
    const char *input_path = argc > 1 ? argv[1] : "emg_raw_input.csv";
    const char *float_path = argc > 2 ? argv[2] : "emg_process_output_float.csv";
    const char *output_path = argc > 3 ? argv[3] : "emg_comparison.csv";

    try {
        std::ifstream raw(input_path), ref(float_path);
        std::ofstream output(output_path);
        if (!raw || !ref || !output)
            throw std::runtime_error("Cannot open input/reference/output CSV");

        // Stage 1 export: exact AXI words in and out (transaction 0 = reset).
        std::ofstream axis_in("emg_axis_input_words.csv");
        std::ofstream axis_out("emg_axis_expected_output.csv");
        if (!axis_in || !axis_out)
            throw std::runtime_error("Cannot open AXI vector export CSV");

        std::string raw_line, ref_line;
        if (!std::getline(raw, raw_line) || !std::getline(ref, ref_line))
            throw std::runtime_error("Missing CSV header");
        if (raw_line.find("Ch1_Raw_mV") == std::string::npos ||
            ref_line.find("Ch1_Envelope_mV") == std::string::npos)
            throw std::runtime_error("Unexpected CSV columns");

        output << "Frame,Sample_Counter,Channel,Raw_mV,Float_Envelope_mV,Fixed_Envelope_mV,Error_mV,Absolute_Error_mV\n";
        output << std::fixed << std::setprecision(10);
        axis_in << "Transaction,Beat,TDATA_Hex,TKEEP_Hex,TSTRB_Hex,TLAST\n";
        axis_out << "Transaction,TDATA_Hex,Ch1_Fixed_Q15,Ch2_Fixed_Q15,TKEEP_Hex,TSTRB_Hex,TLAST\n";

        hls::stream<axis_t> raw_in;
        hls::stream<axis_t> processed_out;
        const axis_t reset_in = axi_word(0, true);
        write_input_word(axis_in, 0, 0, reset_in);
        raw_in.write(reset_in); // In-band reset at start of recording.
        const uint32_t reset_ack = run_top(raw_in, processed_out);
        if (reset_ack != 0)
            throw std::runtime_error("Reset acknowledgement not zero");
        write_output_word(axis_out, 0, reset_ack);

        ErrorStats stats[2];
        size_t frames = 0;
        while (std::getline(ref, ref_line)) {
            if (ref_line.empty()) continue;
            auto env = split_csv(ref_line);
            if (env.size() < 4) throw std::runtime_error("Malformed envelope row");

            std::string last_raw_counter;
            double first_raw_mv[2] = {0.0, 0.0};
            for (int i = 0; i < EMG_SAMPLES_PER_FRAME; ++i) {
                if (!std::getline(raw, raw_line))
                    throw std::runtime_error("Raw CSV ended mid-frame");
                auto fields = split_csv(raw_line);
                if (fields.size() < 4) throw std::runtime_error("Malformed raw row");
                if (i == 0) {
                    first_raw_mv[0] = std::stod(fields[2]);
                    first_raw_mv[1] = std::stod(fields[3]);
                }
                last_raw_counter = fields[0];
                int16_t ch1 = float_to_fixed(std::stod(fields[2]));
                int16_t ch2 = float_to_fixed(std::stod(fields[3]));
                const axis_t beat_in = axi_word(pack_channels(ch1, ch2),
                    i == EMG_SAMPLES_PER_FRAME - 1);
                write_input_word(axis_in, frames + 1, i, beat_in);
                raw_in.write(beat_in);
            }
            if (last_raw_counter != env[0])
                throw std::runtime_error("Raw/envelope Sample_Counter misalignment at frame " + std::to_string(frames));

            uint32_t packed = run_top(raw_in, processed_out);
            write_output_word(axis_out, frames + 1, packed);
            for (int ch = 0; ch < EMG_CHANNELS; ++ch) {
                double floating = std::stod(env[2 + ch]);
                int16_t fixed = unpack_signed16(packed, ch == 1);
                double reconstructed = fixed_to_float(fixed);
                double error = reconstructed - floating;
                stats[ch].add(error);
                output << frames << ',' << last_raw_counter << ',' << (ch + 1) << ','
                    << first_raw_mv[ch] << ',' << floating << ','
                    << reconstructed << ',' << error << ',' << std::fabs(error) << '\n';
            }
            ++frames;
        }

        if (std::getline(raw, raw_line))
            throw std::runtime_error("Extra raw input after last full frame");
        std::printf("PASS: %zu frames processed, 40 words in / 1 word out per frame; comparison CSV: %s\n",
            frames, output_path);
        stats[0].print("Channel 1");
        stats[1].print("Channel 2");
        return 0;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "FAIL: %s\n", e.what());
        return 1;
    }
}
