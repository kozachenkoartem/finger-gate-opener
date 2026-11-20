#include "sse_session_state.hpp"

namespace fg {
namespace {
constexpr uint64_t kHeartbeatIntervalMs = 15000;
constexpr size_t kSendBatchSize = 8;
}

SseSession::SseSession(std::shared_ptr<AuditEventStream> stream, uint32_t token_generation, uint64_t started_ms)
    : stream_(std::move(stream)), token_generation_(token_generation), last_send_ms_(started_ms) {}

EventStreamResult SseSession::start(AuditCursor cursor)
{
    if (!stream_ || started_) return EventStreamResult::Unavailable;
    const EventStreamResult result = stream_->open(cursor, token_generation_, &replay_);
    if (result == EventStreamResult::Ok) started_ = true;
    return result;
}

bool SseSession::attach(const std::shared_ptr<SseTransport>& transport)
{
    if (!started_ || completed_.load() || !transport) return false;
    transport_ = transport;
    return true;
}

void SseSession::request_close()
{
    closing_.store(true);
    if (stream_) stream_->close();
}

bool SseSession::process(uint32_t current_token_generation, uint64_t now_ms)
{
    return process([current_token_generation] { return current_token_generation; }, now_ms);
}

bool SseSession::process(const std::function<uint32_t()>& current_token_generation, uint64_t now_ms)
{
    if (completed_.load() || !transport_) return false;

    for (size_t sent = 0; sent < kSendBatchSize; ++sent) {
        if (closing_.load() || current_token_generation() != token_generation_ || stream_->closed()) {
            finish();
            return false;
        }
        std::string frame;
        AuditRecord record;
        if (replay_index_ < replay_.events.size()) frame = AuditEventStream::sse_frame(replay_.events[replay_index_++]);
        else if (stream_->take_next(token_generation_, &record)) frame = AuditEventStream::sse_frame(record);
        else if (sent == 0 && now_ms - last_send_ms_ >= kHeartbeatIntervalMs) frame = ": heartbeat\n\n";
        else return false;

        last_send_ms_ = now_ms;
        if (!transport_->send(frame)) {
            write_failed_.store(true);
            request_close();
            finish();
            return false;
        }
    }
    return replay_index_ < replay_.events.size() || stream_->pending();
}

void SseSession::finish()
{
    if (completed_.exchange(true)) return;
    request_close();
}

EventStreamResult SseSessionOwner::admit(const std::shared_ptr<SseSession>& session, AuditCursor cursor)
{
    if (!session) return EventStreamResult::Unavailable;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (session_ || admitting_) return EventStreamResult::Busy;
        admitting_ = true;
    }
    const EventStreamResult result = session->start(cursor);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        admitting_ = false;
        if (result == EventStreamResult::Ok) {
            session_ = session;
        }
    }
    return result;
}

std::shared_ptr<SseSession> SseSessionOwner::snapshot() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return session_;
}

void SseSessionOwner::release(const std::shared_ptr<SseSession>& session)
{
    if (!session) return;
    std::lock_guard<std::mutex> lock(mutex_);
    if (session_ == session) {
        session_.reset();
    }
}

void SseSessionOwner::request_close()
{
    std::shared_ptr<SseSession> session;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        session = session_;
    }
    if (session) session->request_close();
}

}
