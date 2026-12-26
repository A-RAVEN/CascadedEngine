#pragma once
#include "probe_common.h"

#include <map>
#include <optional>

namespace cef_spike {

// A publication comes from the page, the source from this callback, and the
// observation from the backend under test. Never select a publication by target.
class FrameAudit {
public:
    explicit FrameAudit(const Config& config) : config_(config) {}
    void Message(const std::string& text);
    bool Begin(bool cpu, bool closed, double arrival);
    void Copied(double ms);
    void Observe(const FramePixels& source, const FramePixels& destination, double start);
    void Returned();
    std::optional<uint32_t> TakeAck();
    bool TicketsComplete() const { return nextTicket_ == config_.frames; }
    bool Ready() const { return run_.has_value(); }
    bool Ended() const { return end_.has_value(); }
    bool Report(bool completed, const std::string& fatal);

private:
    struct Publication { uint32_t run; int x; int hue; };
    struct Reading {
        uint32_t run = 0, page = 0, ticket = 0;
        bool marked = false, points = false, band = false;
        int barcode = -1, left = -1, right = -1;
        std::string colors;
        std::string Describe() const;
    };
    struct Row {
        uint32_t serial;
        bool cpu;
        double start, copy = -1, total = -1, observation = -1;
        bool ordered = true, redelivery = false;
        bool observed = false, rawBandEqual = false, bandEqual = false;
        Reading source, reference, raw, tested;
        std::string injection;
    };
    void ProtocolError(const std::string& text);
    static Reading Read(const FramePixels& frame);
    void SaveFirstError(const FramePixels& original, const FramePixels& checked);
    const Config& config_;
    uint32_t serial_ = 0, before_ = 0, after_ = 0;
    bool protocolFailed_ = false, saved_ = false;
    std::optional<uint32_t> run_, end_, ack_;
    std::map<uint32_t, Publication> published_;
    std::vector<Row> rows_;
    bool bandInjected_ = false;
    unsigned shortReplays_ = 0;
    uint32_t nextTicket_ = 0, redeliveries_ = 0;
    FramePixels lastDelivery_;
    FramePixels cached_;
};

} // namespace cef_spike
