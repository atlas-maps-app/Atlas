// A hide's return made whole at its first frame back (MapBench's table of hides, through jni/Bridge.cpp's
// Native.lastBack; Engine's hidetable review, 14 December): whether a window came back since the core was hidden (the
// session made a renderer since: Session::last_return's count against its count at the hide) and, if one did, that
// return, the frame kept or made afresh, its ms and its pipelines; with the first frame's delay after the core was
// shown again and its own time. Taken then and there, at that frame: another window's attach after it (VK bench's own
// surface, the facts' screen's) is a return of its own, and nothing changes the record until the next hide's own first
// frame. Not thread-safe: its holder's mutex guards it (the bridge's back_mutex_).
#pragma once

#include "standin/Session.hpp"

#include <cstdint>
#include <limits>

namespace atlas::standin {

class HideBack {
public:
    /// The last first frame back, as it was at that frame.
    struct Back {
        /// The first frames back so far: the rest is the last one's.
        std::uint32_t count = 0;
        /// A window came back since its hide: kept, ms and pipelines are its return's.
        bool returned = false;
        /// That return kept the frame (its targets made again), else made it afresh.
        bool kept = false;
        /// The return's time: the retarget's or the make's.
        double ms = std::numeric_limits<double>::quiet_NaN();
        /// The pipelines the return made (none for a kept frame).
        std::uint32_t pipelines = 0;
        /// The frame began this long after `vk hidden: off`.
        double begun_ms = std::numeric_limits<double>::quiet_NaN();
        /// Its own time.
        double frame_ms = std::numeric_limits<double>::quiet_NaN();
    };

    /// The core hidden, the session having made `returns` returns so far (Session::Return::count).
    void hidden(std::uint32_t returns) noexcept { returns_at_hide_ = returns; }

    /// The first frame since the core was shown again: the session's last return then (`last`), that frame's delay
    /// after the core was shown and its own time, ms.
    void back(const Session::Return& last, double begun_ms, double frame_ms) noexcept {
        Back b;
        b.count = back_.count + 1;
        b.returned = last.count > returns_at_hide_;
        if (b.returned) {
            b.kept = last.kept;
            b.ms = last.ms;
            b.pipelines = last.pipelines;
        }
        b.begun_ms = begun_ms;
        b.frame_ms = frame_ms;
        back_ = b;
    }

    /// The record of the last first frame back (count 0: none yet).
    [[nodiscard]] const Back& last() const noexcept { return back_; }

private:
    std::uint32_t returns_at_hide_ = 0;
    Back back_{};
};

} // namespace atlas::standin
