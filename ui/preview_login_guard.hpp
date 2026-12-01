#pragma once
#include <QHash>
#include <QString>
#include <algorithm>
#include <cmath>

namespace planetcapture::ui {
// 'now' comes from QElapsedTimer, never wall-clock time. A busy verifier is a
// brief capacity condition, not a minute-long password failure ban.
class PreviewLoginGuard {
public:
    enum class Result { Allowed, PeerLimited, Busy };
    struct Decision { Result result; int retrySeconds{}; };
    Decision reserve(const QString& peer, qint64 now) {
        for (auto it = peers_.begin(); it != peers_.end();) {
            if (now - it->start >= WindowMs && it->pending == 0) it = peers_.erase(it);
            else ++it;
        }
        auto it = peers_.find(peer);
        if (it != peers_.end()) {
            expire(it.value(), now);
            if (it->failures >= 5)
                return {Result::PeerLimited, std::max(1, static_cast<int>((WindowMs - (now - it->start) + 999) / 1000))};
            if (it->failures + it->pending >= 5) return {Result::Busy, 2};
        }
        if (pending_ >= 2 || (it == peers_.end() && peers_.size() >= 256)) return {Result::Busy, 2};
        if (!budgetStarted_) { budgetAt_ = now; budgetStarted_ = true; }
        budget_ = std::min(20.0, budget_ + std::max<qint64>(0, now - budgetAt_) / 500.0);
        budgetAt_ = now;
        if (budget_ < 1.0) return {Result::Busy, 1};
        budget_ -= 1.0;
        if (it == peers_.end()) it = peers_.insert(peer, Bucket{now, 0, 0});
        ++it->pending; ++pending_;
        return {Result::Allowed, 0};
    }
    void complete(const QString& peer, bool accepted, qint64 now) {
        auto it = peers_.find(peer);
        if (it == peers_.end() || it->pending <= 0) return;
        --it->pending; --pending_;
        expire(it.value(), now);
        if (accepted) it->failures = 0;
        else ++it->failures;
        if (it->pending == 0 && it->failures == 0) peers_.erase(it);
    }
    void reset() { peers_.clear(); pending_ = 0; budget_ = 20; budgetAt_ = 0; budgetStarted_ = false; }
    int pending() const { return pending_; }
private:
    static constexpr qint64 WindowMs = 60000;
    struct Bucket { qint64 start{}; int failures{}, pending{}; };
    static void expire(Bucket& bucket, qint64 now) {
        if (now - bucket.start >= WindowMs) { bucket.start = now; bucket.failures = 0; }
    }
    QHash<QString, Bucket> peers_;
    int pending_{};
    double budget_{20};
    qint64 budgetAt_{};
    bool budgetStarted_{};
};
}
