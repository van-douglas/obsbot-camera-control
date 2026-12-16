#include "VideoSystem.h"
#include <sys/ioctl.h>
#include <sys/stat.h>

namespace VideoSystem {

std::string sysfsDirectory()
{
    return "/sys/class/video4linux";
}

std::string devicePath(const std::string &node)
{
    return "/dev/" + node;
}

std::string nodeAddress(const std::string &path)
{
    struct stat info{};
    if (stat(path.c_str(), &info) || !S_ISCHR(info.st_mode))
        return {};
    return path + ":" + std::to_string(info.st_ino);
}

int request(int fd, void *data, unsigned long operation)
{
    return ioctl(fd, operation, data);
}

} // namespace VideoSystem
