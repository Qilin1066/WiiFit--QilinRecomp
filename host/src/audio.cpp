#include "qilin/host/audio.hpp"
#include "qilin/host/paths.hpp"
#include "qilin/host/vulkan.hpp"
#include "qilin/program_name.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <utility>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>

namespace qilin::host {

namespace {
AudioShape unpack_shape(uint32_t bits) { return {(bits & 256) != 0, (bits & 512) != 0, int(bits & 255) - 100}; }
// SDL counts its subsystems' users without a lock: the settings menu lists the devices (main thread)
// while the sound thread may reopen its device, each starting and stopping SDL's audio.
std::mutex g_audio_subsystem;
// Through the host's fatal path (vulkan.hpp's die), so the message reaches the log.
[[noreturn]] void fail(const char* what) { die("sound: %s: %s", what, SDL_GetError()); }
// SDL holds this recursive lock while calling feed(). Public methods take
// the lifecycle mutex before this lock; callbacks never take that mutex.
struct StreamLock {
    SDL_AudioStream* stream;
    explicit StreamLock(SDL_AudioStream* s) : stream(SDL_LockAudioStream(s) ? s : nullptr) {}
    ~StreamLock() { if (stream) SDL_UnlockAudioStream(stream); }
    explicit operator bool() const { return stream != nullptr; }
};
// The device `stream` plays on, as it is now. While playing only from its own callback, which has the device
// (playing_device.hpp).
PlayingDevice::Format device_of(SDL_AudioStream* stream) {
    SDL_AudioSpec spec{};
    int frames = 0;
    if (!SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(stream), &spec, &frames)) return {};
    return {spec.freq, frames, spec.channels};
}
size_t frames_of(double ms, unsigned rate) { return static_cast<size_t>(ms * double(rate) / 1000.0); }
// SDL_EVENT_AUDIO_DEVICE_REMOVED may come on any thread: only a flag is set here.
bool SDLCALL removal_watch(void* self, SDL_Event* event) {
    if (event->type == SDL_EVENT_AUDIO_DEVICE_REMOVED && !event->adevice.recording)
        static_cast<AudioOut*>(self)->device_removed(event->adevice.which);
    return true;
}
}  // namespace

// Opening a device: what is asked, and what came of it. It can take the system half a second and more
// (a Bluetooth headset, a driver waking up), so while the game plays a thread of its own does it: in
// push, the game stood still for as long, at every try. (Road Rage's and Ghoulies'.)
struct AudioOut::Opening {
    std::thread thread;
    std::atomic<bool> done{false};
    bool named_only = false;     // the settings' device is back while the default plays, which goes on meanwhile
    bool default_first = false;  // a named device was lost
    unsigned rate = 32000, delay_ms = 0;
    SDL_AudioStream* retired = nullptr;  // the stream before, closed first
    bool initialized = false;            // SDL's audio is started (in and out)
    SDL_AudioStream* stream = nullptr;
    bool named = false, listed = false, refused = false;  // on the settings' device; it is connected; it won't open
    std::string error, refusal;  // (SDL's error text is each thread's own)
};

void AudioOut::device_removed(uint32_t which) {
    if (which != 0 && which == stream_device_.load(std::memory_order_acquire)) removed_.store(true, std::memory_order_release);
}

AudioOut::AudioOut(std::string device, unsigned latency_ms)
    : device_(std::move(device)), latency_ms_(std::clamp(latency_ms, kLeastLatencyMs, kMostLatencyMs)) {
    rate_ = 32000;
    (void)SDL_AddEventWatch(removal_watch, this);
    Opening first;  // (in place: nothing plays yet)
    first.rate = rate_;
    run_opening(first);
    finish_opening(first);
}

std::vector<std::string> AudioOut::playback_devices() {
    std::vector<std::string> out, seen;
    std::lock_guard subsystem(g_audio_subsystem);
    const bool started = SDL_InitSubSystem(SDL_INIT_AUDIO);
    int n = 0;
    if (SDL_AudioDeviceID* ids = started ? SDL_GetAudioPlaybackDevices(&n) : nullptr) {
        for (int i = 0; i < n; ++i)
            if (const char* name = SDL_GetAudioDeviceName(ids[i]); name && *name) {
                seen.emplace_back(name);
                out.push_back(numbered_name(seen.back(), std::ranges::count(seen, seen.back())));
            }
        SDL_free(ids);
    }
    if (started) SDL_QuitSubSystem(SDL_INIT_AUDIO);
    return out;
}

void AudioOut::close(bool fade) {
    if (fade) fade_out();
    if (opening_) {
        if (opening_->thread.joinable()) opening_->thread.join();
        if (opening_->stream) SDL_DestroyAudioStream(opening_->stream);
        audio_initialized_ = audio_initialized_ || opening_->initialized;
        opening_.reset();
    }
    retire();
    if (retired_) SDL_DestroyAudioStream(retired_);
    retired_ = nullptr;
    if (audio_initialized_) {
        std::lock_guard subsystem(g_audio_subsystem);
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }
    audio_initialized_ = false;
}

void AudioOut::retire() {
    callback_stream_.store(nullptr, std::memory_order_release);
    stream_device_.store(0, std::memory_order_release);
    if (!stream_) return;
    {
        // A callback under way holds the stream's lock; those after it find they aren't the chosen
        // stream's. The callback never takes device_mutex_, so waiting for it can't deadlock.
        const StreamLock stream_lock(stream_);
        queue_.clear();
    }
    retired_ = std::exchange(stream_, nullptr);
}

void AudioOut::unavailable(const char* reason) {
    if (!warned_) say_line("sound unavailable: %s: %s (retrying)", reason, SDL_GetError());
    warned_ = true;
    open_failures_.fetch_add(1, std::memory_order_relaxed);
    retry_at_ = std::chrono::steady_clock::now() + std::chrono::seconds(1);
}

void AudioOut::mark_failed(const char* reason) {
    // SDL errors are thread-local: report them on the callback/producer that
    // saw the failure, before the next producer schedules reopening.
    if (!failed_.exchange(true, std::memory_order_acq_rel))
        say_line("sound stream failure: %s: %s", reason, SDL_GetError());
}

// The devices the settings' name fits: the one listed so (playback_devices), then any others of
// that plain name.
static std::vector<SDL_AudioDeviceID> playback_candidates(const std::string& wanted) {
    std::vector<SDL_AudioDeviceID> candidates;
    std::vector<std::string> seen;
    int n = 0;
    if (SDL_AudioDeviceID* ids = SDL_GetAudioPlaybackDevices(&n)) {
        for (int i = 0; i < n; ++i)
            if (const char* name = SDL_GetAudioDeviceName(ids[i])) {
                seen.emplace_back(name);
                if (numbered_name(seen.back(), std::ranges::count(seen, seen.back())) == wanted) candidates.insert(candidates.begin(), ids[i]);
                else if (seen.back() == wanted) candidates.push_back(ids[i]);
            }
        SDL_free(ids);
    }
    return candidates;
}

SDL_AudioStream* AudioOut::start_shared_stream(uint32_t on, unsigned channels, unsigned rate) {
    const SDL_AudioSpec spec{SDL_AUDIO_S16, static_cast<int>(channels), static_cast<int>(rate)};
    const SDL_AudioStreamCallback feed_it = [](void* self, SDL_AudioStream* stream, int additional, int) {
        static_cast<AudioOut*>(self)->feed(stream, additional);
    };
    // A latency under the default needs a device that takes less at a time than the system's usual
    // 10 ms (the target is at least twice a period and 10 ms: audio_limits): a period that fits the
    // latency asked for, 2 to 10 ms in whole milliseconds of the device's rate, which WASAPI's shared
    // mode grants down to its driver's least (IAudioClient3) and the other systems' drivers likewise.
    // One that refuses it is opened with its own. (SDL_AUDIO_DEVICE_SAMPLE_FRAMES set by hand wins.)
    // (Billy Hatcher's.)
    const auto start = [this](SDL_AudioStream* candidate) -> SDL_AudioStream* {
        if (!candidate || paused_ || SDL_ResumeAudioStreamDevice(candidate)) return candidate;
        const std::string error = SDL_GetError();
        SDL_DestroyAudioStream(candidate);
        SDL_SetError("%s", error.c_str());
        return nullptr;
    };
    if (latency_ms_ < kDefaultLatencyMs && !SDL_GetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES)) {
        SDL_AudioSpec own{};
        const int freq = SDL_GetAudioDeviceFormat(on, &own, nullptr) && own.freq > 0 ? own.freq : 48000;
        const int ms = std::clamp((int(latency_ms_) - 10) / 2, 2, 10);
        SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, std::to_string(freq * ms / 1000).c_str());
        SDL_AudioStream* candidate = SDL_OpenAudioDeviceStream(on, &spec, feed_it, this);
        SDL_ResetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES);
        if (auto* started = start(candidate)) return started;
    }
    return start(SDL_OpenAudioDeviceStream(on, &spec, feed_it, this));
}

void AudioOut::adopt_shared_stream(SDL_AudioStream* stream) {
    // Only the chosen stream can read the queue. Stop the old callback
    // before resetting it, after the replacement has started successfully.
    retire();
    if (retired_) SDL_DestroyAudioStream(retired_);
    retired_ = nullptr;
    stream_ = stream;
    queue_.clear();
    const PlayingDevice::Format device = device_of(stream_);  // (just opened)
    playing_on_.set(device);
    device_period_ms_ = device.known() ? double(device.frames) * 1000.0 / double(device.rate) : 0;
    device_rate_ = device.rate > 0 ? static_cast<unsigned>(device.rate) : 0;
    band_limit_.set(rate_, device_rate_);
    apply_limits();
    smoothed_ms_ = target_ms_;
    ratio_ = 1;
    ratio_ppm_.store(1000000, std::memory_order_relaxed);
    queue_.set_crossfade(frames_of(kCrossfadeMs, rate_));
    pause_ramp_.set_rate(rate_);
    pause_ramp_.jump(1.0f);
    pause_faded_.store(false, std::memory_order_relaxed);
    transitions_.set_rate(rate_);
    shaper_.set_rate(rate_);
    applied_shape_ = shape_.load(std::memory_order_relaxed);
    shaper_.jump(unpack_shape(applied_shape_));
    gain_ramp_.set_rate(rate_);
    gain_ramp_.jump(gain_);  // (no callback yet: nothing sounding)
    discontinuity_ = false;
    failed_.store(false, std::memory_order_release);
    removed_.store(false, std::memory_order_release);
    fading_since_ = {};
    stream_device_.store(SDL_GetAudioStreamDevice(stream_), std::memory_order_release);
    fed_at_ = pushed_at_ = opened_at_ = std::chrono::steady_clock::now();
    feeds_seen_ = feeds_.load(std::memory_order_relaxed);
    preferred_probe_ns_ = SDL_GetTicksNS() + (uint64_t{1'000'000'000} << preferred_backoff_);
    callback_stream_.store(stream_, std::memory_order_release);
}

// The settings' device plugged in again while the system's default plays: opened beside it.
void AudioOut::look_for_preferred(uint64_t now) {
    if (!stream_ || opening_ || paused_ || device_.empty() || using_named_device_ || now < preferred_probe_ns_) return;
    preferred_probe_ns_ = now + 1'000'000'000;
    // Listed but refusing to open (held by another program, say): the tries come further apart
    // (finish_opening). Gone from the list: the next one listed is a fresh connection, looked for
    // every second.
    if (playback_candidates(device_).empty()) preferred_backoff_ = 0;
    else open_aside(true);
}

void AudioOut::open_aside(bool named_only) {
    opening_ = std::make_unique<Opening>();
    Opening* const job = opening_.get();
    job->named_only = named_only, job->default_first = !named_only && prefer_default_;
    job->rate = rate_, job->delay_ms = open_delay_ms_;
    job->initialized = audio_initialized_;
    if (!named_only) job->retired = std::exchange(retired_, nullptr), audio_initialized_ = false;  // (the job's until it is done)
    try {
        job->thread = std::thread([this, job] { run_opening(*job); });
    } catch (const std::system_error&) {  // no thread to be had: in place, as it was
        run_opening(*job);
    }
}

void AudioOut::run_opening(Opening& o) {
    if (o.delay_ms) SDL_Delay(o.delay_ms);
    if (!o.named_only) {
        if (o.retired) {
            // SDL's audio is shut with the stream that failed and started afresh.
            SDL_DestroyAudioStream(std::exchange(o.retired, nullptr));
            if (std::exchange(o.initialized, false)) {
                std::lock_guard subsystem(g_audio_subsystem);
                SDL_QuitSubSystem(SDL_INIT_AUDIO);
            }
        }
        SDL_SetHint(SDL_HINT_APP_NAME, app_title());  // the stream's name in the system's volume mixer
        if (!o.initialized) {
            std::lock_guard subsystem(g_audio_subsystem);
            o.initialized = SDL_InitSubSystem(SDL_INIT_AUDIO);
        }
        if (!o.initialized) o.error = SDL_GetError();
    }
    if (o.initialized) {
        // The device asked for, if it's there (Billy Hatcher's); else the system's default, which SDL
        // moves to the new default device when the system's changes.
        // Try the default first after a named device failed. If the default
        // still cannot start, the named output may already be usable again.
        const auto open_default = [&] { o.stream = start_shared_stream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, 2, o.rate); };
        if (o.default_first) open_default();
        if (!o.stream && !device_.empty()) {
            const auto choices = playback_candidates(device_);
            o.listed = !choices.empty();
            for (const auto named : choices)
                if ((o.stream = start_shared_stream(named, 2, o.rate))) {
                    o.named = true;
                    break;
                }
            if (!o.stream && o.listed) o.refused = true, o.refusal = SDL_GetError();
        }
        if (!o.stream && !o.named_only && !o.default_first) open_default();
        if (!o.stream) o.error = SDL_GetError();
    }
    o.done.store(true, std::memory_order_release);
}

void AudioOut::finish_opening(Opening& o) {
    audio_initialized_ = audio_initialized_ || o.initialized;
    if (o.refused && !o.default_first) preferred_backoff_ = std::min(preferred_backoff_ + 1, 5u);  // (look_for_preferred's wait)
    if (o.named_only) {
        if (!o.stream) {
            preferred_probe_ns_ = SDL_GetTicksNS() + (uint64_t{1'000'000'000} << preferred_backoff_);
            return;
        }
    } else if (!o.stream) {
        SDL_SetError("%s", o.error.c_str());
        unavailable(o.initialized ? "no playback device" : "SDL audio cannot start");
        if (std::exchange(audio_initialized_, false)) {
            std::lock_guard subsystem(g_audio_subsystem);
            SDL_QuitSubSystem(SDL_INIT_AUDIO);
        }
        return;
    } else if (!o.default_first && !device_.empty() && !o.named) {
        if (o.refused)
            say_line("the settings' sound device \"%s\" can't be opened (%s): using the system's default", device_.c_str(), o.refusal.c_str());
        else if (!warned_)
            say_line("the settings' sound device \"%s\" isn't connected: using the system's default", device_.c_str());
    }
    rate_ = o.rate;  // (push goes over to the rate it has by now)
    using_named_device_ = o.named;  // (the preferred device's wait is cleared once it has played: push)
    prefer_default_ = false;
    adopt_shared_stream(std::exchange(o.stream, nullptr));
    if (!paused_ && !SDL_ResumeAudioStreamDevice(stream_)) mark_failed("cannot start the device");  // (opened while paused)
    if (o.named_only) say_line("returned to the preferred output %s", device_.c_str());
    if (warned_) {
        say_line("sound output recovered");
        recoveries_.fetch_add(1, std::memory_order_relaxed);
        warned_ = false;
    }
}

void AudioOut::take_opened() {
    if (!opening_ || !opening_->done.load(std::memory_order_acquire)) return;
    // The default still playing is faded out first, over some pushes, rather than cut off (a click).
    if (opening_->named_only && opening_->stream && stream_ && !failed_.load(std::memory_order_acquire)) {
        const auto now = std::chrono::steady_clock::now();
        if (fading_since_ == std::chrono::steady_clock::time_point{}) {
            const StreamLock stream_lock(stream_);
            pause_ramp_.set(0.0f);
            fading_since_ = now;
        }
        if (!pause_faded_.load(std::memory_order_relaxed) && now - fading_since_ < std::chrono::milliseconds(50)) return;
    }
    const std::unique_ptr<Opening> o = std::move(opening_);
    if (o->thread.joinable()) o->thread.join();
    finish_opening(*o);
}

AudioOut::~AudioOut() {
    SDL_RemoveEventWatch(removal_watch, this);
    const std::lock_guard lock(device_mutex_);
    close(true);
}

// The device's thread: SDL needs `bytes` more of the stream's own format.
void AudioOut::feed(SDL_AudioStream* stream, int bytes) {
    if (callback_stream_.load(std::memory_order_acquire) != stream) return;
    feeds_.fetch_add(1, std::memory_order_relaxed);  // (alive: push's look)
    playing_on_.set(device_of(stream));
    if (bytes <= 0) return;
    const size_t frames = (static_cast<size_t>(bytes) + 3) / 4;
    feeding_.resize(frames * 2);
    callbacks_.fetch_add(1, std::memory_order_relaxed);
    if (const uint32_t shape = shape_.load(std::memory_order_relaxed); shape != applied_shape_) {
        applied_shape_ = shape;
        shaper_.set(unpack_shape(shape));
    }
    bool ran_dry;
    const size_t n = queue_.pull(feeding_.data(), frames, ran_dry);
    if (ran_dry) empty_.fetch_add(1, std::memory_order_relaxed), dry_total_.fetch_add(1, std::memory_order_relaxed);
    // Everything asked for is given, what the queue lacks as silence: a gap's edges are ramped over
    // 2 ms (AudioTransitions) instead of clicking, and SDL's resampler
    // runs on through the gap rather than keeping old sound for when it ends.
    transitions_.process(feeding_.data(), n, frames, discontinuity_);
    discontinuity_ = false;
    shaper_.process(feeding_.data(), frames);
    gain_ramp_.process(feeding_.data(), frames);   // (the volume)
    pause_ramp_.process(feeding_.data(), frames);  // (a pause's or a close's fade)
    pause_faded_.store(pause_ramp_.now() == 0.0f, std::memory_order_relaxed);
    if (!SDL_PutAudioStreamData(stream, band_limit_.process(feeding_.data(), frames, 2), static_cast<int>(frames * 4))) mark_failed("cannot queue samples");
}

void AudioOut::push(const int16_t* lr, size_t frames, unsigned rate) {
    if (!frames) return;
    if (!lr || rate == 0 || rate > 192000 || frames > size_t(std::numeric_limits<int>::max()) / 4)
        fail("invalid sound buffer or sample rate");
    const std::lock_guard device_lock(device_mutex_);
    if (paused_) return;
    // A device chosen by name that is unplugged (a USB card pulled, a Bluetooth headset gone) gives no
    // error: SDL moves only a stream on the default device, and keeps this one's going into nothing,
    // which it says by an event (device_removed). One that only goes quiet: its callback
    // silent for a second while the game kept pushing, it is given up for the system's default
    // (Billy Hatcher's keep_playing). A push 250 ms or more after the last (the computer asleep, a
    // long load) starts the look again: then the device isn't the one that stopped.
    const auto now = std::chrono::steady_clock::now();
    const double waited_ms = std::chrono::duration<double, std::milli>(now - pushed_at_).count();
    // A named device that has played for kPreferredHealthy clears its wait (try_preferred_device).
    if (!stream_) {
        fed_at_ = now;
    } else if (const uint64_t feeds = feeds_.load(std::memory_order_relaxed);
               feeds != feeds_seen_ || now - pushed_at_ >= std::chrono::milliseconds(250)) {
        if (feeds != feeds_seen_ && using_named_device_ && now - opened_at_ >= kPreferredHealthy) preferred_backoff_ = 0;
        feeds_seen_ = feeds, fed_at_ = now;
        // (On the default, later: SDL moves its streams to a new default itself, and asks for nothing while that one opens.)
    } else if (now - fed_at_ > std::chrono::milliseconds(using_named_device_ ? 1000 : 2500)) {
        say_line("sound: the device stopped asking for sound (unplugged?): reopening playback");
        failed_.store(true, std::memory_order_release);
        fed_at_ = now;
    }
    pushed_at_ = now;
    if (const bool removed = removed_.exchange(false, std::memory_order_acq_rel); failed_.exchange(false, std::memory_order_acq_rel) || removed) {
        prefer_default_ = stream_ && using_named_device_;
        // A named device that opened but failed or went quiet waits longer before it is taken back
        // (a listed device that never asks for sound would otherwise swap with the default every ~2 s).
        if (prefer_default_ && !removed && now - opened_at_ < kPreferredHealthy) preferred_backoff_ = std::min(preferred_backoff_ + 1, 5u);
        if (removed) {
            say_line("sound: the output device was disconnected: opening another");
            warned_ = true;
            retry_at_ = {};
        } else {
            unavailable("the audio stream failed");
        }
        retire();
    }
    take_opened();
    if (!stream_) {
        if (!opening_ && now >= retry_at_) {
            rate_ = rate;
            open_aside(false);
        }
        outage_us_.fetch_add(static_cast<uint64_t>(double(frames) * 1e6 / double(rate)), std::memory_order_relaxed);
        return;
    }
    look_for_preferred(SDL_GetTicksNS());
    // SDL moves a stream on the system's default device to the new default when the system's
    // changes, and that device takes its sound in pieces of its own size: the period asked for at
    // open (a short one for a low latency) isn't asked of it. The queue's target follows the period,
    // read again twice a second, so a longer one doesn't run it dry until a restart; what is queued
    // stays. (As its own callbacks last had it: asked here, SDL waited for the device, playing_device.hpp.)
    double period = 0;
    unsigned device_rate = 0;
    if (now - period_read_at_ >= std::chrono::milliseconds(500)) {
        period_read_at_ = now;
        if (const PlayingDevice::Format device = playing_on_.get(); device.known())
            period = double(device.frames) * 1000.0 / double(device.rate), device_rate = static_cast<unsigned>(device.rate);
    }
    const StreamLock stream_lock(stream_);
    if (!stream_lock) {
        mark_failed("cannot lock the audio stream");
        return;
    }
    if (device_rate) device_rate_ = device_rate, band_limit_.set(rate_, device_rate_);
    if (period > 0 && std::fabs(period - device_period_ms_) >= 0.5) {
        const double was = device_period_ms_;
        set_device_period(period);
        say_line("sound: the device's period is now %.1f ms (was %.1f): aiming for %.1f ms queued", period, was,
                     target_ms_);
    }
    // The queue kept running dry: more is held from here, and less again after a calm minute (AudioCushion).
    const uint64_t now_ms = SDL_GetTicks();
    if (const uint32_t dry = dry_total_.load(std::memory_order_relaxed); dry != dry_seen_) {
        dry_seen_ = dry;
        cushion_.dry(now_ms, waited_ms);
    }
    if (const int cushion = cushion_.ms(now_ms); cushion != cushion_ms_) {
        const bool more = cushion > cushion_ms_;
        cushion_ms_ = cushion;
        apply_limits();
        say_line("sound: %s: %.0f ms queued ahead now",
                 more ? "the queue keeps running dry, so more is held" : "no gap for a while, so less is held again", target_ms_);
    }
    size_t before, dropped;
    {
        if (rate != rate_) {
            // The game's sound changed its rate (32 <-> 48 kHz). What is queued was made at the old one:
            // it is made again at the new (AudioQueue::resample) and plays on, as do the edges' and the
            // volume's ramps. (All of it was dropped: a gap of the whole queue at every change.) What
            // SDL's stream still holds stays: SDL converts it in the format it was put in. (AV-Flipper's.)
            const SDL_AudioSpec spec{SDL_AUDIO_S16, 2, static_cast<int>(rate)};
            if (!SDL_SetAudioStreamFormat(stream_, &spec, nullptr)) { mark_failed("cannot change format"); return; }
            queue_.resample(rate_, rate);
            rate_ = rate;
            transitions_.retime(rate_);
            shaper_.set_rate(rate_);
            gain_ramp_.set_rate(rate_);
            pause_ramp_.set_rate(rate_);
            band_limit_.set(rate_, device_rate_);
            queue_.set_crossfade(frames_of(kCrossfadeMs, rate_));
            apply_limits();
        }
        before = queue_.size();
        dropped = queue_.push(lr, frames);
    }
    if (dropped) {
        if (!queue_.crossfaded()) discontinuity_ = true;  // (under the stream's lock, as feed is; crossfaded: nothing left to bridge)
        dropped_.fetch_add(1, std::memory_order_relaxed);
        dropped_us_.fetch_add(static_cast<uint64_t>(double(dropped) * 1e6 / double(rate)), std::memory_order_relaxed);
        smoothed_ms_ = target_ms_;
    }
    const double ms = double(before) * 1000.0 / double(rate);
    // Smoothed over about 50 pushes (a quarter second at 5 ms each): the drift is slow.
    smoothed_ms_ += ((dropped ? target_ms_ : ms) - smoothed_ms_) * 0.02;
    const double ratio = audio_rate_ratio(smoothed_ms_, target_ms_);
    if (std::fabs(ratio - ratio_) >= 0.0001) {  // SDL rebuilds its resampler: not for every push
        if (!SDL_SetAudioStreamFrequencyRatio(stream_, static_cast<float>(ratio))) { mark_failed("cannot change rate correction"); return; }
        ratio_ = ratio;
        ratio_ppm_.store(static_cast<uint32_t>(std::lround(ratio * 1e6)), std::memory_order_relaxed);
    }
    const auto us = static_cast<uint32_t>(ms * 1000.0);
    sum_us_.fetch_add(us, std::memory_order_relaxed);
    pushes_.fetch_add(1, std::memory_order_relaxed);
    uint32_t m = max_us_.load(std::memory_order_relaxed);
    while (us > m && !max_us_.compare_exchange_weak(m, us, std::memory_order_relaxed)) {}
}

void AudioOut::set_shape(const AudioShape& s) {
    shape_.store(uint32_t(std::clamp(s.balance, -100, 100) + 100) | (s.mono ? 256u : 0u) | (s.night ? 512u : 0u), std::memory_order_relaxed);
}

void AudioOut::set_volume(unsigned percent, bool muted) {
    const std::lock_guard device_lock(device_mutex_);
    const float gain = muted ? 0.0f : float(std::min(percent, 100u)) / 100.0f;
    if (gain == gain_) return;
    gain_ = gain;  // retained while unavailable, and taken at open
    if (!stream_) return;
    const StreamLock stream_lock(stream_);
    if (!stream_lock) {
        mark_failed("cannot lock the audio stream");
        return;
    }
    gain_ramp_.set(gain);  // (on the samples, over 10 ms: feed)
}

void AudioOut::set_paused(bool paused) {
    const std::lock_guard device_lock(device_mutex_);
    if (paused == paused_) return;
    // The sound fades out over 10 ms before the device stops, which in the middle of a waveform
    // clicks (AV-Flipper's); what comes after a pause fades in as any start does (AudioTransitions).
    if (paused) fade_out();
    paused_ = paused;  // a replacement opens in the same state
    fed_at_ = pushed_at_ = std::chrono::steady_clock::now();
    feeds_seen_ = feeds_.load(std::memory_order_relaxed);
    if (!stream_ || (!paused && failed_.load(std::memory_order_acquire))) return;
    if (!paused) {
        if (const PlayingDevice::Format device = playing_on_.get(); device.known()) {
            const StreamLock stream_lock(stream_);
            if (!stream_lock) { mark_failed("cannot lock the audio stream"); return; }
            set_device_period(double(device.frames) * 1000.0 / double(device.rate));
            device_rate_ = static_cast<unsigned>(device.rate), band_limit_.set(rate_, device_rate_);
        }
        if (failed_.load(std::memory_order_acquire)) return;
    }
    if (!(paused ? SDL_PauseAudioStreamDevice(stream_) : SDL_ResumeAudioStreamDevice(stream_))) {
        if (paused) mark_failed("cannot pause the device");
        else mark_failed("cannot resume the device");
    }
    if (!paused) return;

    const StreamLock stream_lock(stream_);
    if (!stream_lock) {
        mark_failed("cannot lock the audio stream");
        return;
    }
    // A resumed game starts with fresh samples, including the SDL buffer.
    queue_.clear();
    smoothed_ms_ = target_ms_;
    ratio_ = 1.0;
    ratio_ppm_.store(1000000, std::memory_order_relaxed);
    transitions_.set_rate(rate_);
    gain_ramp_.jump(gain_);
    pause_ramp_.jump(1.0f);
    pause_faded_.store(false, std::memory_order_relaxed);
    discontinuity_ = false;
    if (!SDL_ClearAudioStream(stream_)) mark_failed("cannot clear audio on pause");
    if (!SDL_SetAudioStreamFrequencyRatio(stream_, 1.0f)) mark_failed("cannot reset playback speed on pause");
}

// The queue's target and cap for a device period, without emptying it (device_mutex_ and the
// stream's lock held, or no stream).
void AudioOut::set_device_period(double period_ms) {
    device_period_ms_ = period_ms;
    apply_limits();
}

// The queue's target and cap for the latency asked for, the device's period and the cushion, what is
// queued kept but for what is over the new cap.
void AudioOut::apply_limits() {
    const AudioLimits limits = audio_limits(double(latency_ms_), device_period_ms_, double(cushion_ms_));
    target_ms_ = limits.target_ms, cap_ms_ = limits.cap_ms;
    const size_t before = queue_.size();
    if (queue_.set_limits(frames_of(target_ms_, rate_), frames_of(cap_ms_, rate_))) {
        const size_t dropped = before - queue_.size();
        if (!queue_.crossfaded()) discontinuity_ = true;
        dropped_.fetch_add(1, std::memory_order_relaxed);
        dropped_us_.fetch_add(static_cast<uint64_t>(double(dropped) * 1e6 / double(rate_)), std::memory_order_relaxed);
        smoothed_ms_ = target_ms_;
    }
}

// The sound brought to silence by feed over 10 ms, then a device period for that to be heard before
// the caller stops the device: at most about 60 ms, for one that has stopped asking. device_mutex_ held.
void AudioOut::fade_out() {
    if (!stream_ || paused_ || failed_.load(std::memory_order_acquire) || removed_.load(std::memory_order_acquire) ||
        pause_faded_.load(std::memory_order_relaxed)) return;
    {
        const StreamLock stream_lock(stream_);
        pause_ramp_.set(0.0f);
        pause_faded_.store(false, std::memory_order_relaxed);
    }
    const uint64_t start = SDL_GetTicksNS();
    while (!pause_faded_.load(std::memory_order_relaxed) && SDL_GetTicksNS() - start < 40'000'000) SDL_Delay(1);
    if (pause_faded_.load(std::memory_order_relaxed)) SDL_DelayNS(static_cast<uint64_t>(std::clamp(device_period_ms_, 1.0, 20.0) * 1e6));
}

void AudioOut::set_device_period_for_test(double period_ms) {
    const std::lock_guard device_lock(device_mutex_);
    if (!stream_) return set_device_period(period_ms);
    const StreamLock stream_lock(stream_);
    if (!stream_lock) {
        mark_failed("cannot lock the audio stream");
        return;
    }
    set_device_period(period_ms);
}

void AudioOut::stop_device_for_test() {
    const std::lock_guard device_lock(device_mutex_);
    if (stream_) (void)SDL_PauseAudioStreamDevice(stream_);
}

AudioOut::Stats AudioOut::take_stats() {
    Stats s;
    s.open_failures = open_failures_.exchange(0, std::memory_order_relaxed);
    s.recoveries = recoveries_.exchange(0, std::memory_order_relaxed);
    s.outage_ms = double(outage_us_.exchange(0, std::memory_order_relaxed)) / 1000.0;
    s.pushes = pushes_.exchange(0, std::memory_order_relaxed);
    const uint64_t sum = sum_us_.exchange(0, std::memory_order_relaxed);
    s.average_ms = s.pushes ? double(sum) / double(s.pushes) / 1000.0 : 0;
    s.max_ms = max_us_.exchange(0, std::memory_order_relaxed) / 1000.0;
    s.empty = empty_.exchange(0, std::memory_order_relaxed);
    s.dropped = dropped_.exchange(0, std::memory_order_relaxed);
    s.callbacks = callbacks_.exchange(0, std::memory_order_relaxed);
    s.dropped_ms = double(dropped_us_.exchange(0, std::memory_order_relaxed)) / 1000.0;
    s.ratio = ratio_ppm_.load(std::memory_order_relaxed) / 1e6;
    return s;
}

}  // namespace qilin::host
