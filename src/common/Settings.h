#ifndef GTK_SETTINGS_H
#define GTK_SETTINGS_H

#include <functional>
#include <map>
#include <string>

using Values = std::map<std::string, int>;

class Settings
{
public:
    explicit Settings(const char *filename);
    bool valid() const { return m_valid; }
    const Values &get(const std::string &section) const;
    std::string name(const std::string &section) const;
    bool rename(const std::string &section, const std::string &label);
    bool put(const std::string &section, const Values &values);
    bool update(const std::string &section, const Values &changes);

private:
    struct Section {
        Values values;
        std::string name;
    };
    using Sections = std::map<std::string, Section>;
    bool load(Sections &output) const;
    bool write(const std::string &section, const std::function<void(Section &)> &change);
    std::string m_path;
    Sections m_sections;
    bool m_valid;
};

#endif
