#ifndef OBSBOT_SIMULATED_CAMERA_H
#define OBSBOT_SIMULATED_CAMERA_H

#include "ObsbotUvc.h"
#include <linux/videodev2.h>
#include <map>
#include <string>

struct SimulatedCamera
{
    enum class Model { Generic, Meet2, MeetSe2 };
    struct Control {
        int value = 0;
        int min = 0;
        int max = 100;
        int step = 1;
        uint32_t flags = 0;
    };

    static SimulatedCamera &connect(unsigned node, unsigned port, Model model = Model::Generic);
    void disconnect();

    std::string path;
    std::string name;
    std::string driver = "uvcvideo";
    uint32_t capabilities = V4L2_CAP_VIDEO_CAPTURE | V4L2_CAP_STREAMING;
    std::map<uint32_t, Control> controls;
    ObsbotUvc::Payload status{};
    unsigned probes = 0;
    unsigned writes = 0;
    bool failReads = false;
    bool failWrites = false;
    bool ignoreWrites = false;
};

#endif
