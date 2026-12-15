#ifndef GTK_SETTINGS_H
#define GTK_SETTINGS_H

#include <map>
#include <string>

using Values = std::map<std::string, int>;

class Settings
{
public:
    explicit Settings(const char *filename);
    bool valid() const { return m_valid; }
    const Values &get(const std::string &section) const;
    bool put(const std::string &section, const Values &values);
    bool update(const std::string &section, const Values &changes);

private:
    bool load();
    std::string m_path;
    std::map<std::string, Values> m_sections;
    bool m_valid;
};

#endif
