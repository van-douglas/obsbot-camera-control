#ifndef OBSBOT_UVC_H
#define OBSBOT_UVC_H

#include "VideoSystem.h"
#include <array>
#include <cstdint>
#include <linux/usb/video.h>
#include <linux/uvcvideo.h>
#include <sys/ioctl.h>

namespace ObsbotUvc {

using Payload = std::array<unsigned char, 60>;
enum class Request : uint8_t { GetCurrent = UVC_GET_CUR, SetCurrent = UVC_SET_CUR, GetMinimum = UVC_GET_MIN };
enum class Opcode : uint8_t {
    NoiseReduction = 0x0a,
    MicrophoneDuringSleep = 0x13,
    Mirror = 0x14,
    AudioAutoGain = 0x17,
    StatusLight = 0x1a,
    RadioDistance = 0x1b,
    Microphone = 0x1c
};

inline bool query(int fd, Request request, Payload &data, uint8_t selector = 6)
{
    uvc_xu_control_query query{2, selector, static_cast<uint8_t>(request), static_cast<uint16_t>(data.size()), data.data()};
    return VideoSystem::request(fd, &query, UVCIOC_CTRL_QUERY) == 0;
}

inline bool readStatus(int fd, Payload &status, uint8_t length)
{
    return query(fd, Request::GetCurrent, status) && status[0] == length;
}

inline bool setByte(int fd, Opcode opcode, uint8_t value)
{
    Payload command{static_cast<uint8_t>(opcode), 0x01, value};
    return query(fd, Request::SetCurrent, command);
}

} // namespace ObsbotUvc

#endif
