#include "ControlFiles.h"

#include <juce_core/juce_core.h>

#if JUCE_MAC || JUCE_LINUX
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace synth::control
{
#if JUCE_MAC || JUCE_LINUX
namespace
{
struct Descriptor
{
    int fd;
    ~Descriptor()
    {
        if (fd >= 0)
            ::close(fd);
    }
};

bool validLeaf(const std::string& name)
{
    return !name.empty() && name.size() <= 200 && name.front() != '.'
        && name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 ._-") == std::string::npos;
}
} // namespace

Files::~Files()
{
    if (enabled())
        ::close(directory);
}

bool Files::select(const char* path)
{
    directory = ::open(path, O_DIRECTORY | O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    return enabled();
}

std::string Files::readPreset(const std::string& name, std::string& data) const
{
    if (!enabled() || !validLeaf(name) || !name.ends_with(".SynthiaPreset"))
        return "select --root and supply a .SynthiaPreset filename";

    Descriptor file { ::openat(directory, name.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC) };
    struct stat info {};
    if (file.fd < 0 || ::fstat(file.fd, &info) != 0 || !S_ISREG(info.st_mode) || info.st_nlink != 1)
        return "expected an existing regular preset without links";
    if (info.st_size > maxBytes)
        return "preset exceeds byte limit";

    char buffer[8192];
    for (;;)
    {
        const auto count = ::read(file.fd, buffer, sizeof(buffer));
        if (count == 0)
            return {};
        if (count < 0 || data.size() + static_cast<size_t>(count) > maxBytes)
            return "cannot read bounded preset";
        data.append(buffer, static_cast<size_t>(count));
    }
}

std::string Files::checkOutput(const std::string& name, bool overwrite) const
{
    if (!enabled() || !validLeaf(name) || !(name.ends_with(".wav") || name.ends_with(".SynthiaPreset")))
        return "select --root and supply a plain output filename";
    if (overwrite && !allowOverwrite)
        return "overwrite requires --allow-overwrite";

    struct stat info {};
    if (::fstatat(directory, name.c_str(), &info, AT_SYMLINK_NOFOLLOW) != 0)
        return errno == ENOENT ? "" : "cannot inspect destination";
    if (!S_ISREG(info.st_mode) || info.st_nlink != 1)
        return "destination must be a regular file without links";
    return overwrite ? "" : "destination exists";
}

std::string Files::publish(const std::string& name, const std::string& data, bool overwrite) const
{
    if (auto error = checkOutput(name, overwrite); !error.empty())
        return error;

    const auto temp = ".synthia-" + juce::Uuid().toString().toStdString();
    Descriptor file { ::openat(directory, temp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600) };
    if (file.fd < 0)
        return "cannot stage output";
    const juce::ScopeGuard cleanup { [&] { ::unlinkat(directory, temp.c_str(), 0); } };

    for (size_t offset = 0; offset < data.size();)
    {
        const auto written = ::write(file.fd, data.data() + offset, data.size() - offset);
        if (written <= 0 || interrupted)
            return "write failed";
        offset += static_cast<size_t>(written);
    }
    if (::fsync(file.fd) != 0 || ::close(std::exchange(file.fd, -1)) != 0 || interrupted)
        return "cannot finish output";

    // Publish the completed inode in one step. linkat fails if another job
    // claimed the requested filename after the preflight check.
    const int result = overwrite ? ::renameat(directory, temp.c_str(), directory, name.c_str())
                                 : ::linkat(directory, temp.c_str(), directory, name.c_str(), 0);
    return result == 0 ? "" : "cannot publish destination";
}
#else
Files::~Files() = default;
bool Files::select(const char*) { return false; }
std::string Files::readPreset(const std::string&, std::string&) const { return "local files unavailable"; }
std::string Files::checkOutput(const std::string&, bool) const { return "local files unavailable"; }
std::string Files::publish(const std::string&, const std::string&, bool) const { return "local files unavailable"; }
#endif
} // namespace synth::control
