#ifndef OBSBOT_UVC_H
#define OBSBOT_UVC_H

#include <array>
#include <cstdint>
#include <linux/usb/video.h>
#include <linux/uvcvideo.h>
#include <sys/ioctl.h>

namespace ObsbotUvc {

using Payload = std::array<unsigned char, 60>;
constexpr uint8_t Mirror = 0x14;
constexpr uint8_t AudioAutoGain = 0x17;

inline bool query(int fd, unsigned char request, Payload &data, uint8_t selector = 6)
{
    uvc_xu_control_query query{2, selector, request, static_cast<uint16_t>(data.size()), data.data()};
    return ioctl(fd, UVCIOC_CTRL_QUERY, &query) == 0;
}

inline bool readStatus(int fd, Payload &status, uint8_t length)
{
    return query(fd, UVC_GET_CUR, status) && status[0] == length;
}

inline bool setByte(int fd, uint8_t opcode, uint8_t value)
{
    Payload command{opcode, 0x01, value};
    return query(fd, UVC_SET_CUR, command);
}

} // namespace ObsbotUvc

#endif
