// dsack_responder.hpp - a select that ends its cycle with nothing behind it
// references: Macintosh IIci Developer Notes ch. 3; Guide to the Macintosh Family Hardware 2e ch. 4

#pragma once

#include <string>

#include "happymac/core/device.hpp"

namespace happymac {

// the decoder acknowledges a select with no device: undriven data
// an empty ram bank is one: its cycle runs, nothing answers
class DsackResponder : public Device {
public:
    explicit DsackResponder(std::string name) : name_(std::move(name)) {}
    const std::string& name() const override { return name_; }
    void access(BusCycle& c, Address) override {
        if (c.kind == AccessKind::InterruptAck) return;
        c.termination = Termination::Dtack;
    }

private:
    std::string name_;
};

}  // namespace happymac
