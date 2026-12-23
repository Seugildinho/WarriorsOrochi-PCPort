// The GS frontend with and without vertices, on recorded battles.
// With PCSX2 drawing, the frontend only has to follow registers and transfers
// (GSRasterBackend::DrawsPrimitives). This feeds the captures (logs/defeito-*.ogif)
// to two frontends, one per mode, and after every VBlank compares their state and
// every backend call that is not a primitive; then it times both.
// usage: orochi_gif_bench <capture.ogif> [...]
#include "runtime/gs/gs_backend.h"
#include "runtime/gs/gs_frontend.h"
#include "runtime/ps2_memory.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <vector>

namespace
{
constexpr size_t kRegisterBytes = 13u * 8u;

struct Calls
{
    uint64_t hash = 1469598103934665603ull, count = 0u, primitives = 0u;
    void add(const void *data, size_t size)
    {
        for (size_t i = 0; i < size; ++i)
            hash = (hash ^ static_cast<const uint8_t *>(data)[i]) * 1099511628211ull;
        ++count;
    }
};

class Recorder final : public GSRasterBackend
{
public:
    Recorder(Calls &calls, bool draws) : m_calls(calls), m_draws(draws) {}
    void Initialize(uint8_t *, uint32_t) override {}
    void Reset() override { m_calls.add("R", 1u); }
    void Submit(const GSPrimitiveBatch &) override { ++m_calls.primitives; }
    bool DrawsPrimitives() const override { return m_draws; }
    void LoadClut(const GSTex0Reg &tex0, const GSTexClutReg &) override
    {
        const uint64_t values[] = {tex0.tbp0, tex0.tbw, tex0.psm, tex0.tw, tex0.th, tex0.cbp, tex0.cpsm, tex0.csm, tex0.csa, tex0.cld};
        m_calls.add(values, sizeof(values));
    }
    void BeginTransfer(const GSTransferCommand &) override { m_calls.add("T", 1u); }
    void UploadImage(const uint8_t *data, uint32_t size) override
    {
        m_calls.add(&size, 4u);
        m_calls.add(data, std::min<uint32_t>(size, 64u));
    }
    void Flush() override { m_calls.add("F", 1u); }
    void TextureFlush() override { m_calls.add("X", 1u); }
    void Sync(GSSyncReason) override { m_calls.add("S", 1u); }
    PresentationFrame Present(const GSPresentationRequest &) override { return {}; }
    bool ClearFramebuffer(const GSContext &, uint32_t) override { m_calls.add("C", 1u); return true; }
    uint32_t ConsumeLocalToHostBytes(uint8_t *, uint32_t) override { return 0u; }
    uint32_t ReadVram(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) const override { return 0u; }
    void WriteVram(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) override { m_calls.add("W", 1u); }
    void SnapshotVram(std::vector<uint8_t> &out) const override { out.clear(); }
    GSTransferSnapshot GetTransferSnapshot() const override { return {}; }

private:
    Calls &m_calls;
    bool m_draws;
};

struct Frontend
{
    Calls calls;
    std::vector<uint8_t> vram = std::vector<uint8_t>(4u << 20);
    std::unique_ptr<GS> gs = std::make_unique<GS>();
    explicit Frontend(bool draws)
    {
        gs->init(vram.data(), static_cast<uint32_t>(vram.size()));
        gs->setDebugHistoryPaused(true);
        gs->setRasterBackend(std::make_unique<Recorder>(calls, draws));
        calls = {};
    }
};

bool sameState(const GSDebugSnapshot &a, const GSDebugSnapshot &b)
{
    // Field by field where padding could differ; the contexts are plain registers.
    return std::memcmp(a.ctx, b.ctx, sizeof(a.ctx)) == 0 && std::memcmp(&a.prim, &b.prim, sizeof(a.prim)) == 0 &&
           std::memcmp(&a.texa, &b.texa, sizeof(a.texa)) == 0 && std::memcmp(&a.texclut, &b.texclut, sizeof(a.texclut)) == 0 &&
           a.scanmsk == b.scanmsk && a.dimx == b.dimx && a.dthe == b.dthe && a.colclamp == b.colclamp &&
           std::memcmp(&a.bitbltbuf, &b.bitbltbuf, sizeof(a.bitbltbuf)) == 0 &&
           std::memcmp(&a.trxpos, &b.trxpos, sizeof(a.trxpos)) == 0 && std::memcmp(&a.trxreg, &b.trxreg, sizeof(a.trxreg)) == 0 &&
           a.trxdir == b.trxdir;
}

// The packets as the GIF arbiter hands them over: each ends at an EOP tag.
std::vector<std::pair<const uint8_t *, uint32_t>> packets(const std::vector<uint8_t> &stream)
{
    std::vector<std::pair<const uint8_t *, uint32_t>> out;
    size_t start = 0, at = 0;
    while (at + 16u <= stream.size())
    {
        uint64_t tag;
        std::memcpy(&tag, stream.data() + at, 8);
        const size_t loops = tag & 0x7FFFu, format = (tag >> 58) & 3u, registers = ((tag >> 60) & 15u) ? (tag >> 60) & 15u : 16u;
        at += 16u + (format == 0 ? loops * registers * 16u : format == 1 ? ((loops * registers + 1u) / 2u) * 16u : loops * 16u);
        if (at > stream.size())
            break;
        if (tag & (1ull << 15))
        {
            out.emplace_back(stream.data() + start, static_cast<uint32_t>(at - start));
            start = at;
        }
    }
    if (start < stream.size())
        out.emplace_back(stream.data() + start, static_cast<uint32_t>(stream.size() - start));
    return out;
}
}

int main(int argc, char **argv)
{
    bool allSame = argc > 1;
    for (int file = 1; file < argc; ++file)
    {
        std::ifstream input(argv[file], std::ios::binary);
        const std::vector<uint8_t> capture(std::istreambuf_iterator<char>(input), {});
        if (capture.size() < 4u || std::memcmp(capture.data(), "OGIF", 4) != 0)
        {
            std::printf("%s: not a capture\n", argv[file]);
            allSame = false;
            continue;
        }
        std::vector<std::vector<uint8_t>> frames;
        for (size_t at = 4u; at + kRegisterBytes + 4u <= capture.size();)
        {
            uint32_t size;
            std::memcpy(&size, capture.data() + at + kRegisterBytes, 4);
            at += kRegisterBytes + 4u;
            frames.emplace_back(capture.begin() + static_cast<std::ptrdiff_t>(at),
                                capture.begin() + static_cast<std::ptrdiff_t>(std::min(at + size, capture.size())));
            at += size;
        }
        Frontend full(true), registers(false);
        size_t different = 0u, count = 0u;
        for (const auto &frame : frames)
        {
            const auto list = packets(frame);
            count += list.size();
            for (const auto &[data, size] : list)
            {
                full.gs->processGIFPacket(data, size);
                registers.gs->processGIFPacket(data, size);
            }
            different += !sameState(full.gs->getDebugSnapshot(), registers.gs->getDebugSnapshot()) ||
                         full.calls.hash != registers.calls.hash || full.calls.count != registers.calls.count;
        }
        const bool same = different == 0u && registers.calls.primitives == 0u && full.calls.primitives != 0u;
        allSame &= same;
        double times[2]{};
        for (const bool draws : {true, false})
        {
            Frontend timed(draws);
            std::vector<double> each;
            for (const auto &frame : frames)
            {
                const auto list = packets(frame);
                const auto start = std::chrono::steady_clock::now();
                for (const auto &[data, size] : list)
                    timed.gs->processGIFPacket(data, size);
                each.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
            }
            std::nth_element(each.begin(), each.begin() + static_cast<std::ptrdiff_t>(each.size() / 2u), each.end());
            times[draws ? 0 : 1] = each[each.size() / 2u];
        }
        std::printf("%s: %zu VBlanks, %zu packets and %llu primitives per VBlank; %s (%llu other calls); %.2f ms -> %.2f ms per VBlank\n",
                    argv[file], frames.size(), count / std::max<size_t>(frames.size(), 1u),
                    static_cast<unsigned long long>(full.calls.primitives / std::max<size_t>(frames.size(), 1u)),
                    same ? "same state" : "DIFFERENT", static_cast<unsigned long long>(full.calls.count), times[0], times[1]);
    }
    std::printf("result: %s\n", allSame ? "PASS" : "FAIL");
    return allSame ? 0 : 1;
}
