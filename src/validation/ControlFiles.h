#pragma once

#include <csignal>
#include <string>

namespace synth::control
{
constexpr int maxBytes = 1024 * 1024;
extern volatile std::sig_atomic_t interrupted;

// The user grants one directory at process launch. Requests can name only
// direct children, never change this directory or request a directory scan.
class Files
{
public:
    Files() = default;
    ~Files();
    bool select(const char* path);
    bool enabled() const { return directory >= 0; }
    bool allowOverwrite = false;

    std::string readPreset(const std::string& name, std::string& data) const;
    std::string checkOutput(const std::string& name, bool overwrite) const;
    std::string publish(const std::string& name, const std::string& data, bool overwrite) const;

private:
    int directory = -1;
};
} // namespace synth::control
