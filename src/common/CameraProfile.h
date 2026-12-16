#ifndef GTK_CAMERA_PROFILE_H
#define GTK_CAMERA_PROFILE_H

#include "V4l2Backend.h"
#include "Settings.h"
#include <functional>
#include <memory>

struct CameraFeature
{
    enum class Kind { Switch, Choice, Number, Duration, Restart, Info, Upload };
    enum class Storage { Preset, Setting, Transient };
    using Read = std::function<std::optional<int>()>;
    using Write = std::function<bool(int)>;

    std::string page, group, key, title;
    Kind kind = Kind::Info;
    Read read;
    Write write;
    Storage storage = Storage::Transient;
    std::string description;
    std::vector<std::pair<int, std::string>> choices;
    int min = 0, max = 1, step = 1, divisor = 1;
    int pageSteps = 10;
    std::function<bool()> enabled = [] { return true; };
    bool live = false;
    std::string disabledDescription;
    bool accepts(int value) const;
};

class CameraProfile
{
public:
    explicit CameraProfile(V4l2Backend &backend) : camera(backend) {}
    virtual ~CameraProfile() = default;
    virtual std::string id() const = 0;
    virtual std::string name() const = 0;
    virtual void discover() = 0;
    virtual bool poll() { return false; }
    virtual bool supportsRotation() const { return false; }
    virtual int rotation() const { return 0; }
    virtual std::string address() const = 0;
    virtual std::string port() const = 0;
    virtual std::function<bool(const uint8_t *, size_t)> uploader() const { return {}; }
    virtual Values uploadSettings() const { return {}; }

    std::vector<CameraFeature> features;
    unsigned previewRate = 0;
    Values capture() const;
    bool apply(const Values &settings, bool preset, Values &applied);

protected:
    V4l2Backend &camera;
    CameraFeature &add(std::string key, std::string title, CameraFeature::Kind kind,
                       CameraFeature::Read read, CameraFeature::Write write = {},
                       CameraFeature::Storage storage = CameraFeature::Storage::Preset);
    void group(const char *page, const char *title);
    void standardFraming(std::function<bool()> manual);
    void standardImage();
    using ControlId = V4l2Backend::ControlId;
    void number(const char *key, const char *title, ControlId control, int divisor = 1,
                std::function<bool()> enabled = [] { return true; });
private:
    std::string m_page, m_group;
};

struct CameraDevice
{
    std::string path, name, model, port, address;
};

class CameraDiscovery
{
public:
    std::vector<CameraDevice> scan();

private:
    std::map<std::string, std::optional<CameraDevice>> m_nodes;
};

std::unique_ptr<CameraProfile> makeMeetSe2Profile(V4l2Backend &camera);
std::unique_ptr<CameraProfile> openCamera(V4l2Backend &camera, const CameraDevice &device);
#endif
