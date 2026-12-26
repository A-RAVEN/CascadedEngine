#include "frame_audit.h"
#include "png_wic.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <sstream>
#include <utility>

namespace cef_spike {
namespace {
bool Same(Rgb a, Rgb b) { return a.r == b.r && a.g == b.g && a.b == b.b; }

bool EqualScan(const FramePixels& a, const FramePixels& b) {
    for (uint32_t x = 0; x < kWidth; ++x) {
        if (!Same(SamplePixel(a, x, 280), SamplePixel(b, x, 280))) return false;
    }
    return true;
}

int BandX(uint32_t page) { return int((uint64_t(page) * 7) % (kWidth + 240)) - 240; }
int Hue(uint32_t page) { return int((uint64_t(page) * 3) % 360); }

void Distribution(const char* name, const std::vector<double>& series) {
    if (series.empty()) {
        Log("DIST metric=%s count=0 unavailable", name);
        return;
    }
    auto range = std::minmax_element(series.begin(), series.end());
    Log("DIST metric=%s count=%zu min=%.9f p50=%.9f p95=%.9f p99=%.9f max=%.9f", name, series.size(),
        *range.first, Percentile(series, 50), Percentile(series, 95), Percentile(series, 99), *range.second);
}
} // namespace

void FrameAudit::ProtocolError(const std::string& text) {
    protocolFailed_ = true;
    Log("PROTOCOL error=%s", text.c_str());
}

void FrameAudit::Message(const std::string& text) {
    std::istringstream line(text);
    std::string prefix, event, extra;
    uint32_t run, page;
    int x, hue;
    if (!(line >> prefix >> event >> run) || prefix != "OSR") return ProtocolError(text);
    if (event == "publish" && (line >> page >> x >> hue)) {
        if (BandX(page) != x || Hue(page) != hue ||
            !published_.emplace(page, Publication{run, x, hue}).second) ProtocolError(text);
    } else if (event == "ready" && !run_) {
        run_ = run;
    } else if (event == "end" && (line >> page) && run_ == run && !end_) {
        end_ = page;
    } else return ProtocolError(text);
    if (line >> extra) ProtocolError(text);
}

bool FrameAudit::Begin(bool cpu, bool closed, double arrival) {
    ++serial_;
    if (closed || !Ready()) {
        ++(closed ? after_ : before_);
        Log("OUTSIDE serial=%u cpu=%d start=%.9f phase=%s", serial_, cpu, arrival, closed ? "sealed" : "navigation");
        return false;
    }
    rows_.push_back(Row{serial_, cpu, arrival});
    return true;
}

void FrameAudit::Copied(double ms) { rows_.back().copy = ms; }
void FrameAudit::Returned() { rows_.back().total = NowMilliseconds() - rows_.back().start; }
std::optional<uint32_t> FrameAudit::TakeAck() { return std::exchange(ack_, std::nullopt); }

std::string FrameAudit::Reading::Describe() const {
    std::ostringstream result;
    result << run << ':' << page << ':' << ticket << ':' << marked << ':' << barcode << ':'
           << points << ':' << colors << ':' << band << ':' << left << ':' << right;
    return result.str();
}

FrameAudit::Reading FrameAudit::Read(const FramePixels& frame) {
    Reading result;
    if (frame.width != kWidth || frame.height != kHeight || frame.data.size() != size_t(kWidth) * kHeight * 4)
        return result;
    auto bitfield = [&](int x, int y, int stride, unsigned count, uint32_t& value) {
        for (unsigned bit = 0; bit < count; ++bit) {
            auto pixel = SamplePixel(frame, x + bit * stride + stride / 2, y);
            if (Same(pixel, {255, 255, 255})) value |= 1u << bit;
            else if (!Same(pixel, {0, 0, 0})) return false;
        }
        return true;
    };
    uint32_t check = 0;
    result.marked = bitfield(128, 184, 8, 32, result.run) && bitfield(384, 184, 8, 32, result.page) &&
                    bitfield(640, 184, 8, 32, result.ticket) && bitfield(896, 184, 8, 32, check) &&
                    check == ~(result.run ^ result.page ^ result.ticket);
    uint32_t barcode = 0;
    if (bitfield(kBarcodeX, kBarcodeY + kBarcodeBitHeight / 2, kBarcodeBitWidth, 16, barcode))
        result.barcode = int(barcode);
    result.points = true;
    for (const auto& point : kSamplePoints) {
        auto rgb = SamplePixel(frame, point.x, point.y);
        result.points &= Same(rgb, {point.r, point.g, point.b});
        char hex[8]{};
        std::snprintf(hex, sizeof(hex), "%02x%02x%02x", unsigned(rgb.r), unsigned(rgb.g), unsigned(rgb.b));
        result.colors += hex;
    }
    // The original HSL stops are fully saturated at 0,120,240. Only a pixel
    // adjacent to a blue stop can quantize to the background inside the band.
    const int origin = BandX(result.page);
    result.band = true;
    for (int x = 0; x < int(kWidth); ++x) {
        const int local = x - origin;
        const bool inside = local >= 0 && local < 240;
        const bool blue = Same(SamplePixel(frame, x, 280), {0, 0, 255});
        if (!blue) {
            if (result.left < 0) result.left = x;
            result.right = x;
            if (!inside) result.band = false;
        } else if (inside) {
            int stop = (local + 60) / 120;
            if ((local != stop * 120 && local + 1 != stop * 120) ||
                (Hue(result.page) + stop * 120) % 360 != 240) result.band = false;
        }
    }
    return result;
}

void FrameAudit::SaveFirstError(const FramePixels& original, const FramePixels& checked) {
    if (saved_) return;
    saved_ = true;
    std::string error;
    if (!EnsureDirectory(config_.outDir) ||
        !SaveFrameAsPng(JoinPath(config_.outDir, L"original.png"), original, error) ||
        !SaveFrameAsPng(JoinPath(config_.outDir, L"checked.png"), checked, error))
        ProtocolError("cannot preserve failed image: " + error);
}

void FrameAudit::Observe(const FramePixels& source, const FramePixels& destination, double start) {
    auto& row = rows_.back();
    row.observed = true;
    row.source = Read(source);
    row.reference = row.source;
    row.raw = Read(destination);
    row.rawBandEqual = EqualScan(source, destination);
    const auto& id = row.source;
    if (config_.controlled) {
        row.ordered = id.marked && run_ == id.run && id.page == id.ticket / 5;
        if (row.ordered && id.ticket == nextTicket_) {
            ++nextTicket_;
            if (!TicketsComplete()) ack_ = id.ticket;
            lastDelivery_ = source;
        } else if (row.ordered && nextTicket_ && id.ticket == nextTicket_ - 1) {
            ++redeliveries_;
            row.redelivery = true;
            row.ordered = rows_.size() >= 2 && id.Describe() == rows_[rows_.size() - 2].source.Describe() &&
                          EqualScan(source, lastDelivery_);
        } else row.ordered = false;
    }

    // These controls substitute only a separate observation. The real raw
    // destination above must independently pass even in cache self-test mode.
    const FramePixels* checked = &destination;
    FramePixels changed;
    const bool cache = config_.gate == Gate::CacheHandle;
    if ((cache || config_.fault == "stale") && rows_.size() == 1) cached_ = destination;
    const bool advanced = rows_.size() > 1 && id.marked && rows_.front().source.marked &&
                          id.run == rows_.front().source.run && id.page > rows_.front().source.page;
    const bool corruptBand = config_.fault == "band" && !bandInjected_ &&
                             row.raw.left >= 0 && row.raw.right - row.raw.left >= 2;
    if (advanced && (cache || (config_.fault == "stale" && shortReplays_ < 2))) {
        row.injection = cache ? "cache" : "stale";
        if (!cache) ++shortReplays_;
        checked = &cached_;
    } else if (corruptBand || (rows_.size() == 1 &&
                               (config_.fault == "corner" || config_.fault == "missing"))) {
        row.injection = config_.fault;
        changed = destination;
        if (corruptBand) {
            // Choose a pixel strictly inside the delivered band, without moving the edges.
            int x = (row.raw.left + row.raw.right) / 2;
            auto green = 4 * (280 * kWidth + x) + 1;
            changed.data.at(green) = changed.data.at(green) == 255 ? 254 : 255;
            bandInjected_ = true;
            Log("FAULT band x=%d y=280 left=%d right=%d", x, row.raw.left, row.raw.right);
        } else if (row.injection == "corner") {
            const auto corner = kSamplePoints[0];
            changed.data.at(4 * (corner.y * kWidth + corner.x) + 1) ^= 0xff;
        } else row.reference.marked = false;
        checked = &changed;
    }
    row.tested = checked == &destination ? row.raw : Read(*checked);
    row.bandEqual = checked == &destination ? row.rawBandEqual : EqualScan(source, *checked);
    if (!id.marked || !id.points || !id.band || id.barcode != int(id.page & 0xffff) ||
        !row.tested.marked || row.tested.run != id.run || row.tested.ticket != id.ticket ||
        row.tested.page != id.page || row.tested.barcode != id.barcode || !row.tested.points ||
        !row.tested.band || !row.bandEqual || !row.rawBandEqual)
        SaveFirstError(destination, *checked);
    if (row.injection == "missing") SaveFirstError(destination, *checked);
    row.observation = NowMilliseconds() - start;
}

// Join after the JS end marker. A missing publication, invalid source or
// backwards step can never contribute to the numerator.
bool FrameAudit::Report(bool completed, const std::string& fatal) {
    if (!end_ || !run_ || published_.size() != uint64_t(end_.value_or(0)) + 1)
        ProtocolError("incomplete publication stream");
    for (auto const& [page, pub] : published_) {
        if (pub.run != run_ || !end_ || page > *end_) ProtocolError("publication outside document");
    }
    size_t good = 0, bad = 0, unknown = 0, repeated = 0, gaps = 0, advanced = 0, stale = 0;
    bool rawOk = true, channels = true, cacheOnly = true;
    std::optional<uint32_t> previous;
    std::vector<double> intervals, copies, costs, observation;
    const bool cpu = config_.gate == Gate::NoSharedTexture;
    for (size_t index = 0; index < rows_.size(); ++index) {
        auto const& row = rows_[index];
        double gap = -1;
        if (index) {
            gap = row.start - rows_[index - 1].start;
            intervals.push_back(gap);
        }
        if (row.copy >= 0) copies.push_back(row.copy);
        costs.push_back(row.total);
        if (row.observation >= 0) observation.push_back(row.observation);
        const auto& src = row.source;
        const auto& tested = row.tested;
        auto it = published_.find(src.page);
        channels &= row.cpu == cpu;
        auto linked = [&](const Reading& reference) {
            return row.observed && reference.marked && reference.run == run_ && it != published_.end() &&
                   it->second.run == reference.run && !protocolFailed_ &&
                   (config_.controlled ? row.ordered
                                       : reference.ticket == reference.page);
        };
        bool backwards = previous && src.page < *previous;
        if (linked(src) && !backwards) {
            if (previous && src.page == *previous) ++repeated;
            if (previous && src.page > *previous) {
                ++advanced;
                gaps += src.page - *previous - 1;
            }
            previous = src.page;
        }
        auto check = [&](const Reading& reference, const Reading& image, bool equalBand) -> std::string {
            if (!linked(reference)) return "unresolved";
            if (backwards) return "regressed";
            if (!src.points || !image.points) return "points";
            if (!image.marked || image.run != src.run || src.barcode != int(src.page & 0xffff)) return "identity";
            if (image.page < src.page && image.barcode == int(image.page & 0xffff)) return "stale";
            if (image.page != src.page || image.ticket != src.ticket || image.barcode != src.barcode) return "identity";
            if (!equalBand || !image.band || !src.band) return "band";
            return "match";
        };
        auto original = check(src, row.raw, row.rawBandEqual);
        auto outcome = check(row.reference, tested, row.bandEqual);
        rawOk &= original == "match";
        if (outcome == "unresolved") ++unknown;
        else if (outcome == "match") ++good;
        else {
            ++bad;
            if (outcome == "stale") ++stale;
            else cacheOnly = false;
        }
        Log("FRAME n=%zu serial=%u cpu=%d start=%.9f gap=%.9f copy=%.9f observe=%.9f total=%.9f "
            "redelivery=%d src=%s reference=%s raw=%s checked=%s scan=%d/%d injection=%s rawResult=%s result=%s", index + 1,
            row.serial, row.cpu, row.start, gap, row.copy, row.observation, row.total, row.redelivery, src.Describe().c_str(),
            row.reference.Describe().c_str(), row.raw.Describe().c_str(), tested.Describe().c_str(), row.rawBandEqual, row.bandEqual,
            row.injection.empty() ? "none" : row.injection.c_str(), original.c_str(), outcome.c_str());
    }
    const auto count = rows_.size();
    bool complete = completed && fatal.empty() && !protocolFailed_ && channels &&
                    (config_.controlled ? (TicketsComplete() && count == nextTicket_ + redeliveries_) : count == config_.frames) &&
                    count > 0 && copies.size() == count && intervals.size() + 1 == count && observation.size() == count;
    Log("WINDOW before=%u measured=%zu after=%u callbacks=%u publications=%zu advanced=%zu skipped=%zu repeats=%zu",
        before_, count, after_, serial_, published_.size(), advanced, gaps, repeated);
    Log("CONTENT matches=%zu errors=%zu unknown=%zu stale=%zu rawOk=%d agreed=%d", good, bad, unknown, stale,
        rawOk, complete && good == count && rawOk);
    Distribution("interval", intervals);
    Distribution(cpu ? "cpu-copy" : "open-copy-wait", copies);
    Distribution("observation", observation);
    Distribution("consumer", costs);
    const bool enough = count >= kMinSamples;
    if (config_.gate == Gate::CacheHandle) {
        const bool detected = complete && rawOk && !unknown && cacheOnly && stale && advanced;
        Log("[1.2] cache-handle 帧计数器停滞 detected=%d contentPass=0", detected);
        return detected;
    }
    bool passed = complete && rawOk && good == count && advanced;
    if (config_.controlled) {
        Log("CONTROL delivered=%zu tickets=%u redeliveries=%u repeated=%zu performance=not-applicable",
            count, nextTicket_, redeliveries_, repeated);
        return passed && repeated > redeliveries_;
    }
    double budget = 1000.0 / kWindowlessFrameRate;
    bool timely = enough && intervals.size() + 1 == count && copies.size() == count &&
                  Percentile(intervals, 95) <= 2 * budget && Percentile(copies, 95) <= budget;
    Log("CONTINUOUS rate=%d enough=%d perf=%s sourceProgress=%zu", kWindowlessFrameRate, enough,
        cpu ? "record-only" : (timely ? "pass" : "fail"), advanced);
    if (cpu && !intervals.empty()) Log("CPU fps=%.6f", 1000.0 * intervals.size() / (rows_.back().start - rows_.front().start));
    return passed && enough && (cpu || timely);
}
} // namespace cef_spike
