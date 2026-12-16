#ifndef OBSBOT_VIDEO_SYSTEM_H
#define OBSBOT_VIDEO_SYSTEM_H

#include <string>

// Linux video device access. Tests link an isolated implementation of these operations.
namespace VideoSystem {

std::string sysfsDirectory();
std::string devicePath(const std::string &node);
std::string nodeAddress(const std::string &path);
int request(int fd, void *data, unsigned long operation);

} // namespace VideoSystem

#endif
