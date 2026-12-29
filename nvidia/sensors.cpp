// SPDX-License-Identifier: MIT
#include "sensors.hpp"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>

namespace windfall::nvidia {

bool Sensors::start() try {
    page_ = c_.bus_.alloc(sizeof(rm::Readings));
    const rm::ShareReadings share{page_.address()};
    c_.control(c_.info_.client, c_.info_.subdevice, rm::kShareReadings, &share, sizeof share);
    on_ = true;
    const rm::PollReadings poll{rm::kReadClocks | rm::kReadPerformance | rm::kReadPower | rm::kReadTemperature, kInterval, 0};
    c_.control(c_.info_.client, c_.info_.subdevice, rm::kPollReadings, &poll, sizeof poll);
    return true;
} catch (const Error &e) {
    c_.bus_.log(std::string("no readings of power and temperature: ") + e.what());
    stop();
    return false;
}

// The firmware knows the page until it ends itself: it takes no address 0 (error 0x1f on an RTX PRO 6000). The bus never uses a page again.
void Sensors::stop() {
    if (!on_) return;
    on_ = false;
    try {
        const rm::PollReadings poll{0, 0, 0};
        c_.control(c_.info_.client, c_.info_.subdevice, rm::kPollReadings, &poll, sizeof poll);
    } catch (const Error &e) {
        c_.bus_.log(std::string("the readings don't stop: ") + e.what());
    }
}

// A copy that the firmware didn't change meanwhile
template <class T> std::optional<T> Sensors::part(const T &shared, Part &last) {
    static_assert(offsetof(T, time) == 0 && sizeof(T) % 8 == 0);
    const auto *from = reinterpret_cast<const uint64_t *>(&shared);
    for (int i = 0; i < 10; i++) {
        uint64_t words[sizeof(T) / 8];
        c_.bus_.sync(&shared, sizeof shared);
        words[0] = __atomic_load_n(from, __ATOMIC_ACQUIRE);
        for (size_t w = 1; w < sizeof(T) / 8; w++) words[w] = __atomic_load_n(from + w, __ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        const uint64_t time = words[0];
        if (!time) return {};
        c_.bus_.sync(from, sizeof *from); // the time again, from memory
        if (time == ~0ull || (time >= rm::kReadingCount && time & 1) || __atomic_load_n(from, __ATOMIC_RELAXED) != time) {
            c_.bus_.delay_us(5);
            continue;
        }
        const uint64_t now = c_.bus_.now_us();
        if (time != last.time) last = {time, now};
        else if (now - last.seen > kOld) return {};
        T v;
        memcpy(&v, words, sizeof v);
        return v;
    }
    return {};
}

Readings Sensors::read() {
    Readings r;
    if (!on_) return r;
    c_.bus_.barrier();
    const auto &p = *reinterpret_cast<const rm::Readings *>(page_.cpu);
    const auto positive = [](uint32_t v) { return v && v <= INT32_MAX ? int32_t(v) : -1; }; // 0: this card doesn't measure it
    if (const auto v = part(p.power, parts_[0])) r.power = positive(v->card);
    if (const auto v = part(p.averagePower, parts_[1])) r.averagePower = positive(v->card);
    if (const auto v = part(p.powerLimit, parts_[2])) r.powerLimit = positive(v->enforced);
    if (const auto v = part(p.temperature[0], parts_[3])) r.temperature = v->value;
    if (const auto v = part(p.temperature[1], parts_[4]); v && v->value) r.memoryTemperature = v->value;
    if (const auto v = part(p.clocks, parts_[5])) r.graphicsClock = positive(v->graphics), r.memoryClock = positive(v->memory);
    if (const auto v = part(p.throttle, parts_[6])) r.slowed = int32_t(v->reasons & 0x1ff);
    if (const auto v = part(p.busy, parts_[7])) r.busy = int32_t(v->graphics & INT32_MAX);
    if (const auto v = part(p.state, parts_[8]); v && v->mask) r.state = __builtin_ctz(v->mask);
    return r;
}

std::string describe_slowed(int32_t reasons) {
    if (reasons < 0) return "?";
    static const char *const names[] = {"idle", "set", "power", "hardware", "sync", "heat", "hardware-heat", "power-brake", "display"};
    std::string s;
    for (int i = 0; i < 9; i++)
        if (reasons >> i & 1) s += (s.empty() ? "" : "+") + std::string(names[i]);
    return s.empty() ? "nothing" : s;
}

std::string readings_header() { return "  power  average   limit    GPU  memory   GPU MHz  mem MHz  state   busy  slowed by"; }

std::string readings_line(const Readings &r) {
    const auto number = [](bool there, double value, int width, int digits, const char *unit) {
        char text[32];
        if (there) snprintf(text, sizeof text, "%*.*f%s", width, digits, value, unit);
        else snprintf(text, sizeof text, "%*s%*s", width, "-", int(strlen(unit)), "");
        return std::string(text);
    };
    const auto watts = [&](int32_t mw, int width) { return number(mw >= 0, mw / 1e3, width, 1, "W"); };
    const auto degrees = [&](int32_t t, int width) { return number(t != Readings::kNone, t / 256.0, width, 0, "C"); };
    return watts(r.power, 6) + watts(r.averagePower, 8) + watts(r.powerLimit, 7) + degrees(r.temperature, 6) + degrees(r.memoryTemperature, 7) +
           number(r.graphicsClock >= 0, r.graphicsClock, 10, 0, "") + number(r.memoryClock >= 0, r.memoryClock, 9, 0, "") +
           (r.state >= 0 ? (r.state < 10 ? "     P" : "    P") + std::to_string(r.state) : "      -") + number(r.busy >= 0, r.busy, 7, 0, "") + "  " +
           describe_slowed(r.slowed);
}

SensorFile::SensorFile(const std::string &card, const char *path) : path_(path) {
    unlink(path);
    file_ = open(path, O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
    if (file_ < 0) fail("%s: %s", path, strerror(errno));
    fchmod(file_, 0644); // whatever the umask is
    snprintf(content_.card, sizeof content_.card, "%s", card.c_str());
    content_.server = getpid();
    write({});
}
SensorFile::~SensorFile() {
    unlink(path_.c_str());
    close(file_);
}
void SensorFile::write(const Readings &readings) {
    content_.readings = readings;
    content_.countAgain = ++content_.count;
    if (pwrite(file_, &content_, sizeof content_, 0) != ssize_t(sizeof content_)) fail("%s: %s", path_.c_str(), strerror(errno));
}
std::optional<SensorFile::Content> SensorFile::read(const char *path) {
    const int file = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (file < 0) return {};
    Content c;
    bool good = false;
    for (int i = 0; i < 10 && !good; i++) good = pread(file, &c, sizeof c, 0) == ssize_t(sizeof c) && c.count == c.countAgain;
    close(file);
    if (!good || c.magic != kMagic || c.version != kVersion || c.server <= 0 || (kill(c.server, 0) && errno != EPERM)) return {};
    c.card[sizeof c.card - 1] = 0;
    for (char &x : c.card)
        if (x && (x < ' ' || x > '~')) x = '?';
    return c;
}

} // namespace windfall::nvidia
