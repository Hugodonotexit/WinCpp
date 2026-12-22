// The places a window was at, for its Back and Forward buttons: folders, pages, registry keys.
#pragma once
#include <cstddef>
#include <utility>
#include <vector>

namespace wincpp {

template <class Place>
class History {
  public:
    History() = default;
    explicit History(Place start) : now_(std::move(start)) {}
    const Place& current() const noexcept { return now_; }
    /// Going somewhere new forgets the way forward. Going to where the window already is does nothing.
    void go(Place place) {
        if (place == now_) {
            return;
        }
        back_.push_back(std::move(now_));
        if (back_.size() > kMost) {
            back_.erase(back_.begin());
        }
        forward_.clear();
        now_ = std::move(place);
    }
    bool can_back() const noexcept { return !back_.empty(); }
    bool can_forward() const noexcept { return !forward_.empty(); }
    bool back() { return step(back_, forward_); }
    bool forward() { return step(forward_, back_); }

  private:
    static constexpr std::size_t kMost = 100;
    bool step(std::vector<Place>& from, std::vector<Place>& to) {
        if (from.empty()) {
            return false;
        }
        to.push_back(std::move(now_));
        now_ = std::move(from.back());
        from.pop_back();
        return true;
    }
    Place now_{};
    std::vector<Place> back_, forward_;
};

} // namespace wincpp
