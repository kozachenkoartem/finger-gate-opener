#pragma once

#include <cstdint>

namespace fg {
// Доступ ко всем методам сериализуется внешней блокировкой владельца сети.
class OtaNetworkLease {
public:
    enum class Result { Pending, Granted, Rejected, Missing };
    struct Conditions {
        bool radio_stopped = false;
        bool station_transition = false;
        bool station_disconnecting = false;
        bool events_pending = false;
        bool trial = false;
        bool ap_closing = false;
        bool maintenance_entering = false;
        bool command_pending = false;
        bool reconciliation = false;
    };

    uint32_t request()
    {
        if (id_) return 0;
        id_ = next_++;
        if (!id_) id_ = next_++;
        result_ = Result::Pending;
        return id_;
    }
    void owner_decide(const Conditions& conditions)
    {
        const bool eligible = !conditions.radio_stopped && !conditions.station_transition && !conditions.station_disconnecting &&
            !conditions.events_pending && !conditions.trial && !conditions.ap_closing && !conditions.maintenance_entering &&
            !conditions.command_pending && !conditions.reconciliation;
        if (id_ && result_ == Result::Pending) result_ = eligible ? Result::Granted : Result::Rejected;
    }
    Result result(uint32_t id) const { return id && id == id_ ? result_ : Result::Missing; }
    bool busy() const { return id_ != 0; }
    bool granted() const { return id_ && result_ == Result::Granted; }
    void cancel(uint32_t id) { if (id && id == id_) id_ = 0; }
    void release(uint32_t id) { cancel(id); }

private:
    uint32_t next_ = 1;
    uint32_t id_ = 0;
    Result result_ = Result::Missing;
};

template <typename Release>
class OtaLeaseGuard {
public:
    explicit OtaLeaseGuard(Release release) : release_(release) {}
    OtaLeaseGuard(const OtaLeaseGuard&) = delete;
    OtaLeaseGuard& operator=(const OtaLeaseGuard&) = delete;
    ~OtaLeaseGuard() { if (active_) release_(); }
    void keep_until_restart() { active_ = false; }

private:
    Release release_;
    bool active_ = true;
};
}
