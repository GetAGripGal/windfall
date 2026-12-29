// SPDX-License-Identifier: MIT
// The card's power, temperature and clocks. Its firmware measures them and writes them into a page of host memory; nobody has to
// ask each time. `windfall-nvidia serve` has that page, and passes the readings on in a small file that `windfall-nvidia monitor` reads.
#pragma once
#include "compute.hpp"
#include "rm_abi.hpp"

#include <optional>
#include <string>

namespace windfall::nvidia {

// What is missing is -1 (temperatures: kNone)
struct Readings {
    static constexpr int32_t kNone = INT32_MIN;
    int32_t power = -1, averagePower = -1, powerLimit = -1;     // of the whole card, mW
    int32_t temperature = kNone, memoryTemperature = kNone;     // 1/256 degrees Celsius
    int32_t graphicsClock = -1, memoryClock = -1;               // MHz
    int32_t state = -1, busy = -1;                              // 0: P0, the fastest; how busy the shaders are, as the firmware counts it
    int32_t slowed = -1;                                        // bits: why the clocks aren't higher
    bool any() const { return power >= 0 || averagePower >= 0 || temperature != kNone || graphicsClock >= 0; }
};
std::string describe_slowed(int32_t reasons);
std::string readings_header();
std::string readings_line(const Readings &readings);

class Sensors {
public:
    explicit Sensors(Compute &compute) : c_(compute) {}
    bool start();    // before the host's memory is handed out (Compute::share); false: this firmware doesn't do it
    Readings read(); // costs the card nothing. A part that the firmware hasn't renewed for kOld is left out
    void stop();     // before Compute::stop(); not needed after an error, because the firmware ends then
    static constexpr uint32_t kInterval = 500; // ms, Nvidia's own default
    static constexpr uint64_t kOld = 5000000;  // us

private:
    struct Part { uint64_t time = 0, seen = 0; };
    template <class T> std::optional<T> part(const T &shared, Part &last);
    Compute &c_;
    Memory page_;
    bool on_ = false;
    Part parts_[9];
};

// The file between `serve` and `monitor`. Everybody may read it.
struct SensorFile {
    static constexpr const char *kPath = "/tmp/windfall-nvidia.sensors";
    static constexpr uint32_t kMagic = 0x53564e57, kVersion = 1; // "WNVS"
    struct Content {
        uint32_t magic = kMagic, version = kVersion;
        uint32_t count = 0; // goes up with every reading
        int32_t server = 0; // serve's process ID
        char card[64] = {};
        Readings readings;
        uint32_t countAgain = 0; // differs from `count` if it was read halfway through a change
    };
    explicit SensorFile(const std::string &card, const char *path = kPath); // throws Error
    ~SensorFile();                                                          // and removes it
    SensorFile(const SensorFile &) = delete;
    SensorFile &operator=(const SensorFile &) = delete;
    void write(const Readings &readings);
    static std::optional<Content> read(const char *path = kPath); // nothing: no `serve` runs

private:
    std::string path_;
    int file_ = -1;
    Content content_;
};

} // namespace windfall::nvidia
