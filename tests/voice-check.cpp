// Checks the speaker encoder and the duration predictor against the official implementation on dumps of speech.cpp's
// reference/irodori-tts-v5/dump.py: the speaker condition from the dump's reference latent, and each token's frames
// predicted from the dump's text state, that condition (or the null speaker) and the voice caption's and style's states,
// tags and spans included, against the official's and the length the official run sampled.
//
// usage: voice-check <model.gguf> <dump dir>...

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

#include "duration.h"
#include "meta.h"
#include "npy.h"
#include "speaker.h"

using namespace irodori;

namespace {

std::vector<float> optional(const std::string & path) { return std::filesystem::exists(path) ? read_npy(path).data : std::vector<float>(); }

}  // namespace

int main(int argc, char ** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: %s <model.gguf> <dump dir>...\n", argv[0]);
        return 2;
    }
    try {
        const Kernels kernels = kernels_from_env();
        const Gguf model(argv[1]);
        const SpeakerEncoder speaker(model, kernels);
        const Duration duration(model, kernels);
        bool ok = true;
        for (int a = 2; a < argc; a++) {
            const std::string dir = argv[a];
            const Meta meta(dir);
            std::printf("%s\n", dir.c_str());
            std::vector<float> state;
            if (std::filesystem::exists(dir + "/ref_latent.npy")) {
                state = speaker.encode(read_npy(dir + "/ref_latent.npy").data);
                const std::vector<float> official = read_npy(dir + "/speaker_state.npy").data;
                if (state.size() != official.size()) throw std::runtime_error("the speaker condition is not as large as the official");
                const double d = snr(state.data(), official.data(), state.size());
                std::printf("  speaker condition SNR %6.1f dB\n", d);
                // The official encoder itself, its weights rounded to half precision as the file holds them, gave 35.3 dB
                // on the dump mf-hai, one patch at 17 dB (2026-12-11), and Q8_0's weights put ours at 26.9 dB; a wrong
                // operation falls far below.
                ok = ok && d > (model.tensor("speaker.blk.0.attn_q").type == DType::Q8_0 ? 20 : 30);
            }
            if (!std::filesystem::exists(dir + "/duration_token_frames.npy")) continue;
            const std::vector<int32_t> ids = read_ids(dir + "/duration_ids.npy");
            const std::vector<float> frames = duration.token_frames(ids, read_npy(dir + "/text_state.npy").data, state.empty() ? nullptr : state.data(),
                                                                    optional(dir + "/caption_state.npy"), optional(dir + "/style_state.npy"));
            const std::vector<float> official_frames = read_npy(dir + "/duration_token_frames.npy").data;
            if (frames.size() != official_frames.size()) throw std::runtime_error("the tokens' frames are not as many as the official");
            double worst = 0;
            for (size_t i = 0; i < frames.size(); i++) worst = std::max(worst, (double) std::fabs(frames[i] - official_frames[i]));
            const float sum = Duration::sum(frames), official_sum = Duration::sum(official_frames);
            LengthOptions o;
            const Values length = meta.length();
            if (length.count("duration_scale")) o.duration_scale = std::get<double>(length.at("duration_scale"));
            if (length.count("speed")) o.speed = std::get<double>(length.at("speed"));
            const int ours = duration.length(o, sum).frames;
            const long official = (long) meta.number("latent_frames");
            const double d = snr(frames.data(), official_frames.data(), frames.size());
            std::printf("  duration: %zu tokens' frames SNR %.1f dB, each within %.4f; sum %.4f (official %.4f), %d frames; the official sampled %ld\n",
                        frames.size(), d, worst, sum, official_sum, ours, official);
            // The speaker condition's rounding moves the sum by a tenth of a frame, which may cross a rounding; a wrong
            // rate of a scope or frames of a span move a token's frames by far more.
            ok = ok && std::abs(ours - official) <= 1 && d > 30;
        }
        std::printf(ok ? "ok\n" : "FAILED\n");
        return ok ? 0 : 1;
    } catch (const std::exception & e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
