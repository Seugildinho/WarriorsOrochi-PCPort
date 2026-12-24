// Offline check and timing of translated VU1 programs on recorded inputs.
// The game records them with OROCHI_VU1_SAMPLE=10,28 (src/native_vu1.cpp):
// each sample is the interpreter object as the translation received it plus
// the VU data memory. Every sample runs once on the interpreter and once
// translated (results compared like OROCHI_VU1_VERIFY), then the translation
// is timed on fresh copies.
// usage: orochi_vu1_bench <local/vu1_samples> <local/vu1> [repeats] [program...]
//
// Second mode, for programs no recording has: every translation on random
// registers and VU memory (counts, GIF tags, ordinary and extreme floats)
// against the interpreter, bit by bit, including the packet it sends.
// usage: orochi_vu1_bench --random <inputs per program> <code image dir>...
#include "runtime/gs/gs_frontend.h"
#include "runtime/ps2_vu1.h"
#include "vu1_translation_access.h"
#include "vu1_translated.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <atomic>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace
{
struct Sample
{
    uint32_t program = 0, maxCycles = 0, entry = 0;
    uint64_t hash = 0;
    std::vector<uint8_t> object, data;
};

bool sameState(const VU1State &a, const VU1State &b)
{
    return std::memcmp(a.vf, b.vf, sizeof(a.vf)) == 0 && std::memcmp(a.vi, b.vi, sizeof(a.vi)) == 0 &&
        std::memcmp(a.acc, b.acc, sizeof(a.acc)) == 0 && std::memcmp(&a.q, &b.q, 4) == 0 &&
        std::memcmp(&a.p, &b.p, 4) == 0 && std::memcmp(&a.i, &b.i, 4) == 0 && a.r == b.r && a.pc == b.pc &&
        a.mac == b.mac && a.clip == b.clip && a.status == b.status && a.cycles == b.cycles &&
        a.ebit == b.ebit && a.branchPending == b.branchPending && a.top == b.top && a.itop == b.itop;
}

std::vector<Sample> load(const std::filesystem::path &path)
{
    std::vector<Sample> samples;
    std::ifstream in(path, std::ios::binary);
    for (;;)
    {
        uint32_t header[6];
        if (!in.read(reinterpret_cast<char *>(header), sizeof(header)))
            break;
        Sample s;
        if (header[0] != 0x31535556u || header[4] != sizeof(VU1Interpreter))
        {
            std::fprintf(stderr, "%s: bad sample header (object %u, expected %zu)\n", path.string().c_str(),
                         header[4], sizeof(VU1Interpreter));
            break;
        }
        s.program = header[1];
        s.maxCycles = header[2];
        s.entry = header[5];
        in.read(reinterpret_cast<char *>(&s.hash), sizeof(s.hash));
        s.object.resize(header[4]);
        s.data.resize(header[3]);
        in.read(reinterpret_cast<char *>(s.object.data()), s.object.size());
        if (!in.read(reinterpret_cast<char *>(s.data.data()), s.data.size()))
            break;
        samples.push_back(std::move(s));
    }
    return samples;
}

// The objects are allocated once: construction costs more than the programs.
void restore(VU1Interpreter &vu, const Sample &s)
{
    std::memcpy(static_cast<void *>(&vu), s.object.data(), sizeof(VU1Interpreter));
}
}

// One word of VU memory or of a register, of the kinds the programs work with.
uint32_t randomWord(std::mt19937 &random)
{
    const auto asBits = [](float value) { uint32_t bits; std::memcpy(&bits, &value, 4); return bits; };
    const uint32_t kind = random() % 100u, value = random();
    if (kind < 50u)
        return asBits((static_cast<float>(value % 200001u) - 100000.0f) * (kind < 25u ? 1.0e-5f : 0.02f));
    if (kind < 70u)
        return value % (kind < 60u ? 12u : 120u);
    if (kind < 78u)
        return 0x8000u | (value % 40u);                       // GIF tag: NLOOP with EOP
    if (kind < 86u)
        return 0u;
    if (kind < 90u)
        return static_cast<uint32_t>(-static_cast<int32_t>(value % 9u));
    if (kind < 95u)
        return value;
    static constexpr uint32_t extremes[8] = {0x7F800000u, 0xFF800000u, 0x7FC00000u, 0x7F7FFFFFu,
                                             0x00000001u, 0x80000000u, 0x00800000u, 0x3F800000u};
    return extremes[value % 8u];
}

int randomInputs(unsigned inputs, const std::vector<std::filesystem::path> &imageDirs)
{
    std::mutex output;
    std::atomic<unsigned> next{0}, failures{0}, untested{0};
    const auto worker = [&]
    {
        auto gs = std::make_unique<GS>();
        for (unsigned index; (index = next++) < vu1TranslatedProgramCount;)
        {
            const auto &entry = vu1TranslatedPrograms[index];
            if (!entry.program)
                continue;
            const bool vu0 = entry.codeSize == 0x1000u;
            char name[64];
            std::snprintf(name, sizeof(name), "%s-%016llx.bin", vu0 ? "vu0code" : "vu1code",
                          static_cast<unsigned long long>(entry.codeHash));
            std::vector<uint8_t> code;
            for (const auto &directory : imageDirs)
            {
                std::ifstream file(directory / name, std::ios::binary);
                if (code.empty() && file)
                    code.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
            }
            if (code.empty())
            {
                std::lock_guard lock(output);
                std::printf("program %u: code image %s missing\n", index, name);
                ++untested;
                continue;
            }
            const auto unit = vu0 ? VU1Interpreter::Unit::VU0 : VU1Interpreter::Unit::VU1;
            auto expected = std::make_unique<VU1Interpreter>(unit), actual = std::make_unique<VU1Interpreter>(unit);
            const uint32_t dataSize = vu0 ? 4096u : 16384u, budget = vu0 ? 4000u : 24000u;
            std::mt19937 random(0x57A1u + index);
            unsigned compared = 0, wrong = 0;
            uint64_t cycles = 0;
            for (unsigned input = 0; input < inputs * 12u && compared < inputs; ++input)
            {
                VU1State state{};
                std::vector<uint8_t> data(dataSize);
                for (uint32_t at = 0; at < dataSize; at += 16u)
                {
                    uint32_t words[4];
                    for (uint32_t &word : words)
                        word = randomWord(random);
                    if (random() % 3u == 0u) // a complete GIF tag, so that packets end
                    {
                        words[0] = 0x8000u | (random() % 24u);
                        words[1] = (random() % 4u + 1u) << 28;
                        words[2] = random() & 0x5555u;
                        words[3] = 0u;
                    }
                    std::memcpy(data.data() + at, words, 16);
                }
                for (int reg = 0; reg < 32; ++reg)
                    for (int lane = 0; lane < 4; ++lane)
                    {
                        const uint32_t word = randomWord(random);
                        std::memcpy(&state.vf[reg][lane], &word, 4);
                    }
                for (int reg = 1; reg < 16; ++reg)
                    state.vi[reg] = static_cast<int32_t>(static_cast<int16_t>(random() % (random() % 4u ? 0x60u : 0x400u)));
                state.vf[0][0] = state.vf[0][1] = state.vf[0][2] = 0.0f;
                state.vf[0][3] = 1.0f;
                state.q = 1.0f;
                state.i = 1.0f;
                state.r = 0x3F800000u;
                state.top = random() % 0x200u;
                state.itop = random() % 0x100u;
                state.clip = random() & 0xFFFFFFu;
                state.pc = entry.entry;
                VU1TranslationAccess::restart(*expected, state);
                VU1TranslationAccess::restart(*actual, state);
                std::vector<uint8_t> expectedData = data, actualData = data;
                const uint64_t first = VU1TranslationAccess::cycle(*expected), other = VU1TranslationAccess::cycle(*actual);
                VU1TranslationAccess::interpret(*expected, code.data(), static_cast<uint32_t>(code.size()), expectedData.data(),
                                                dataSize, *gs, nullptr, budget);
                const uint64_t took = VU1TranslationAccess::cycle(*expected) - first;
                // An endless loop on these numbers, or a packet no GIF accepts (the
                // interpreter stops there, the translation goes on): nothing to compare.
                if (took >= budget || VU1TranslationAccess::stopped(*expected))
                {
                    expected = std::make_unique<VU1Interpreter>(unit);
                    continue;
                }
                VU1TranslationAccess::s_suppressPath1 = true;
                entry.program(*actual, actualData.data(), dataSize, *gs, nullptr, budget);
                VU1TranslationAccess::s_suppressPath1 = false;
                VU1State a = expected->state(), b = actual->state();
                a.cycles = b.cycles = 0;
                uint32_t sentA = 0, sentB = 0;
                const uint8_t *packetA = VU1TranslationAccess::packet(*expected, sentA), *packetB = VU1TranslationAccess::packet(*actual, sentB);
                ++compared;
                cycles += took;
                if (sameState(a, b) && expectedData == actualData && took == VU1TranslationAccess::cycle(*actual) - other &&
                    sentA == sentB && std::memcmp(packetA, packetB, sentA) == 0)
                    continue;
                if (++wrong <= 2)
                {
                    std::lock_guard lock(output);
                    std::printf("program %u entry 0x%x input %u: cycles %llu/%llu pc %x/%x mac %x/%x status %x/%x clip %x/%x data=%d packet %u/%u",
                                index, entry.entry, input, static_cast<unsigned long long>(took),
                                static_cast<unsigned long long>(VU1TranslationAccess::cycle(*actual) - other), a.pc, b.pc, a.mac, b.mac,
                                a.status, b.status, a.clip, b.clip, expectedData == actualData, sentA, sentB);
                    for (int reg = 0; reg < 32; ++reg)
                        if (std::memcmp(a.vf[reg], b.vf[reg], 16) != 0)
                            std::printf(" vf%d", reg);
                    for (int reg = 0; reg < 16; ++reg)
                        if (a.vi[reg] != b.vi[reg])
                            std::printf(" vi%d", reg);
                    std::printf("\n");
                }
                expected = std::make_unique<VU1Interpreter>(unit);
                actual = std::make_unique<VU1Interpreter>(unit);
            }
            std::lock_guard lock(output);
            std::printf("program %3u entry 0x%04x: %u inputs, %u different, %llu cycles on average\n", index, entry.entry, compared, wrong,
                        static_cast<unsigned long long>(compared ? cycles / compared : 0u));
            failures += wrong != 0;
            untested += compared < inputs / 10u;
        }
    };
    std::vector<std::thread> threads;
    for (unsigned i = 0; i < std::max(1u, std::thread::hardware_concurrency() / 2u); ++i)
        threads.emplace_back(worker);
    for (auto &thread : threads)
        thread.join();
    std::printf("random inputs: %u entry points, %u wrong, %u hardly tested\n", vu1TranslatedProgramCount, failures.load(), untested.load());
    return failures ? 1 : 0;
}

int main(int argc, char **argv)
{
    if (argc >= 4 && std::string(argv[1]) == "--random")
        return randomInputs(static_cast<unsigned>(std::max(1, std::atoi(argv[2]))), {argv + 3, argv + argc});
    if (argc < 3)
    {
        std::fprintf(stderr, "usage: orochi_vu1_bench <samples dir> <code image dir> [repeats] [program...]\n");
        return 2;
    }
    const std::filesystem::path sampleDir = argv[1], codeDir = argv[2];
    const int repeats = argc > 3 ? std::max(1, std::atoi(argv[3])) : 20;
    std::vector<unsigned> only;
    for (int i = 4; i < argc; ++i)
        only.push_back(static_cast<unsigned>(std::atoi(argv[i])));
    auto gs = std::make_unique<GS>();
    auto expected = std::make_unique<VU1Interpreter>(), actual = std::make_unique<VU1Interpreter>();
    double totalNs = 0.0;
    unsigned totalMismatches = 0;
    for (unsigned index = 0; index < vu1TranslatedProgramCount; ++index)
    {
        if (!only.empty() && std::find(only.begin(), only.end(), index) == only.end())
            continue;
        if (!vu1TranslatedPrograms[index].program)
            continue;
        const auto path = sampleDir / ("program-" + std::to_string(index) + ".bin");
        if (!std::filesystem::exists(path))
            continue;
        const auto samples = load(path);
        if (samples.empty())
            continue;
        const auto &entry = vu1TranslatedPrograms[index];
        char name[64];
        std::snprintf(name, sizeof(name), "vu1code-%016llx.bin", static_cast<unsigned long long>(entry.codeHash));
        std::ifstream codeFile(codeDir / name, std::ios::binary);
        std::vector<uint8_t> code((std::istreambuf_iterator<char>(codeFile)), std::istreambuf_iterator<char>());
        if (code.empty())
        {
            std::fprintf(stderr, "program %u: code image %s missing\n", index, name);
            continue;
        }
        unsigned mismatches = 0, chainedMismatches = 0;
        uint64_t vuCycles = 0;
        double nanoseconds = 0.0;
        for (const Sample &s : samples)
        {
            restore(*expected, s);
            restore(*actual, s);
            std::vector<uint8_t> expectedData = s.data, actualData = s.data;
            VU1TranslationAccess::interpret(*expected, code.data(), static_cast<uint32_t>(code.size()),
                                            expectedData.data(), static_cast<uint32_t>(expectedData.size()), *gs,
                                            nullptr, s.maxCycles);
            VU1TranslationAccess::s_suppressPath1 = true;
            entry.program(*actual, actualData.data(), static_cast<uint32_t>(actualData.size()), *gs, nullptr,
                          s.maxCycles);
            if (!sameState(expected->state(), actual->state()) || expectedData != actualData ||
                VU1TranslationAccess::cycle(*expected) != VU1TranslationAccess::cycle(*actual))
            {
                if (++mismatches <= 3)
                    std::printf("program %u MISMATCH pc=0x%x/0x%x cycles=%llu/%llu mac=%x/%x status=%x/%x clip=%x/%x data=%d\n",
                                index, expected->state().pc, actual->state().pc,
                                static_cast<unsigned long long>(expected->state().cycles),
                                static_cast<unsigned long long>(actual->state().cycles), expected->state().mac,
                                actual->state().mac, expected->state().status, actual->state().status,
                                expected->state().clip, actual->state().clip, expectedData == actualData);
            }
            // Chained: the same program started right after another one, on the
            // scheduler that one left (resetScheduler's drained path). Same
            // result as from the recorded state; only the cycle count moves on.
            {
                std::vector<uint8_t> chainedData = s.data;
                VU1State start = reinterpret_cast<const VU1Interpreter *>(s.object.data())->state();
                VU1TranslationAccess::restart(*actual, start);
                entry.program(*actual, chainedData.data(), static_cast<uint32_t>(chainedData.size()), *gs, nullptr,
                              s.maxCycles);
                VU1State a = expected->state(), b = actual->state();
                a.cycles = b.cycles = 0;
                if (!sameState(a, b) || chainedData != expectedData)
                    ++chainedMismatches;
            }
            restore(*actual, s);
            const uint64_t firstCycle = VU1TranslationAccess::cycle(*actual);
            for (int r = 0; r < repeats; ++r)
            {
                restore(*actual, s);
                std::memcpy(actualData.data(), s.data.data(), s.data.size());
                const auto start = std::chrono::steady_clock::now();
                entry.program(*actual, actualData.data(), static_cast<uint32_t>(actualData.size()), *gs, nullptr,
                              s.maxCycles);
                nanoseconds += std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
                vuCycles += VU1TranslationAccess::cycle(*actual) - firstCycle;
            }
            VU1TranslationAccess::s_suppressPath1 = false;
        }
        const double calls = static_cast<double>(samples.size()) * repeats;
        std::printf("program %u entry 0x%x samples=%zu mismatches=%u chained=%u nsPerCall=%.0f vuCyclesPerCall=%.0f nsPerVuCycle=%.2f\n",
                    index, entry.entry, samples.size(), mismatches, chainedMismatches, nanoseconds / calls, vuCycles / calls,
                    nanoseconds / static_cast<double>(vuCycles));
        totalNs += nanoseconds / calls;
        totalMismatches += mismatches + chainedMismatches;
    }
    std::printf("total mismatches=%u sumNsPerCall=%.0f\n", totalMismatches, totalNs);
    return totalMismatches ? 1 : 0;
}
