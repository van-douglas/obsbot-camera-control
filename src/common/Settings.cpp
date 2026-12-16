#include "Settings.h"
#include <glib.h>
#include <yaml.h>
#include <charconv>
#include <memory>
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

constexpr size_t maxFileBytes = size_t{1024} * 1024;
constexpr size_t maxMappingEntries = 256;
constexpr size_t maxIdentifierBytes = 128;
constexpr size_t maxLabelBytes = 1024;

bool identifier(const std::string &name)
{
    return !name.empty() && name.size() <= maxIdentifierBytes && g_ascii_isalpha(name.front()) &&
           name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") == std::string::npos;
}

bool validName(const std::string &name)
{
    if (name.size() > maxLabelBytes || !g_utf8_validate(name.data(), static_cast<gssize>(name.size()), nullptr))
        return false;
    for (const char *p = name.c_str(); *p; p = g_utf8_next_char(p)) {
        const auto ch = g_utf8_get_char(p);
        if (g_unichar_iscntrl(ch) || ch == 0x2028 || ch == 0x2029 || ch == 0xfffe || ch == 0xffff)
            return false;
    }
    return true;
}

bool readMapping(yaml_document_t &doc, const yaml_node_t *node, std::map<std::string, yaml_node_t *> &items)
{
    if (!node || node->type != YAML_MAPPING_NODE)
        return false;
    for (auto *pair = node->data.mapping.pairs.start; pair != node->data.mapping.pairs.top; ++pair) {
        auto *key = yaml_document_get_node(&doc, pair->key);
        if (items.size() >= maxMappingEntries || !key || key->type != YAML_SCALAR_NODE ||
            key->data.scalar.length > maxIdentifierBytes)
            return false;
        std::string name(reinterpret_cast<char *>(key->data.scalar.value), key->data.scalar.length);
        if (!identifier(name) || !items.emplace(name, yaml_document_get_node(&doc, pair->value)).second)
            return false;
    }
    return true;
}

} // namespace

Settings::Settings(const char *filename)
    : m_path(std::string(g_get_home_dir()) + "/.config/OBSBot-Control/" + filename), m_valid(load(m_sections))
{
}

bool Settings::load(Sections &output) const
{
    const int fd = open(m_path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0)
        return errno == ENOENT;
    struct stat info{};
    if (fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) ||
        info.st_size < 0 || info.st_size > static_cast<off_t>(maxFileBytes)) {
        close(fd);
        return false;
    }

    // A file can grow after fstat. Never read beyond the original budget.
    const auto length = static_cast<size_t>(info.st_size);
    auto data = std::make_unique<unsigned char[]>(length + 1);
    size_t used = 0;
    ssize_t count;
    do {
        count = read(fd, data.get() + used, length + 1 - used);
        if (count > 0)
            used += static_cast<size_t>(count);
    } while (used <= length && (count > 0 || (count < 0 && errno == EINTR)));
    close(fd);
    if (count != 0 || used != length)
        return false;

    yaml_parser_t parser;
    if (!yaml_parser_initialize(&parser))
        return false;
    std::unique_ptr<yaml_parser_t, decltype(&yaml_parser_delete)> cleanup(&parser, yaml_parser_delete);
    yaml_parser_set_input_string(&parser, data.get(), length);
    yaml_document_t doc;
    if (!yaml_parser_load(&parser, &doc))
        return false;
    std::unique_ptr<yaml_document_t, decltype(&yaml_document_delete)> release(&doc, yaml_document_delete);
    std::map<std::string, yaml_node_t *> sections;
    if (!readMapping(doc, yaml_document_get_root_node(&doc), sections))
        return false;
    for (const auto &[section, node] : sections) {
        std::map<std::string, yaml_node_t *> values;
        if (!readMapping(doc, node, values))
            return false;
        for (const auto &[key, value] : values) {
            if (!value || value->type != YAML_SCALAR_NODE || value->data.scalar.length > maxLabelBytes)
                return false;
            const auto *first = reinterpret_cast<const char *>(value->data.scalar.value);
            const auto *end = first + value->data.scalar.length;
            if (key == "name") {
                std::string label(first, end);
                if (!validName(label))
                    return false;
                output[section].name = label;
                continue;
            }
            int number;
            const auto result = std::from_chars(first, end, number);
            if (result.ec != std::errc() || result.ptr != end)
                return false;
            output[section].values[key] = number;
        }
    }
    yaml_document_t extra;
    if (!yaml_parser_load(&parser, &extra))
        return false;
    const bool single = !yaml_document_get_root_node(&extra);
    yaml_document_delete(&extra);
    return single;
}

const Values &Settings::get(const std::string &section) const
{
    static const Values empty;
    const auto it = m_sections.find(section);
    return m_valid && it != m_sections.end() ? it->second.values : empty;
}

std::string Settings::name(const std::string &section) const
{
    const auto it = m_sections.find(section);
    return m_valid && it != m_sections.end() ? it->second.name : std::string{};
}

bool Settings::rename(const std::string &section, const std::string &label)
{
    return validName(label) && write(section, [&](Section &entry) { entry.name = label; });
}

bool Settings::update(const std::string &section, const Values &changes)
{
    return write(section, [&](Section &entry) {
        for (const auto &[key, value] : changes)
            entry.values[key] = value;
    });
}

bool Settings::put(const std::string &section, const Values &values)
{
    return write(section, [&](Section &entry) { entry.values = values; });
}

bool Settings::write(const std::string &section, const std::function<void(Section &)> &change)
{
    if (!m_valid || !identifier(section))
        return false;
    g_autofree char *directory = g_path_get_dirname(m_path.c_str());
    if (g_mkdir_with_parents(directory, 0700) != 0)
        return false;

    // Atomic replacement changes the YAML inode. Keep a stable sibling lock across reload and save.
    struct Lock {
        int fd;
        ~Lock() { if (fd >= 0) close(fd); }
    } lock{open((m_path + ".lock").c_str(), O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600)};
    struct stat info{};
    if (lock.fd < 0 || fstat(lock.fd, &info) != 0 || !S_ISREG(info.st_mode))
        return false;
    // A stalled writer must not block the GTK event loop indefinitely.
    const auto deadline = g_get_monotonic_time() + 250 * G_TIME_SPAN_MILLISECOND;
    while (flock(lock.fd, LOCK_EX | LOCK_NB) != 0) {
        if ((errno != EINTR && errno != EWOULDBLOCK) || g_get_monotonic_time() >= deadline)
            return false;
        g_usleep(1000);
    }

    Sections next;
    if (!load(next))
        return false;
    auto &entry = next[section];
    change(entry);
    if (entry.values.empty() && entry.name.empty())
        next.erase(section);

    if (next.size() > maxMappingEntries)
        return false;
    std::string yaml = next.empty() ? "{}\n" : "";
    for (const auto &[id, entries] : next) {
        if (entries.values.size() + (entries.name.empty() ? 0u : 1u) > maxMappingEntries)
            return false;
        yaml += id + ":\n";
        if (!entries.name.empty()) {
            // YAML single-quoted scalars escape an apostrophe by doubling it.
            yaml += "  name: '";
            for (char ch : entries.name) {
                if (ch == '\'')
                    yaml += ch;
                yaml += ch;
            }
            yaml += "'\n";
        }
        for (const auto &[key, value] : entries.values) {
            if (key == "name" || !identifier(key))
                return false;
            yaml += "  " + key + ": " + std::to_string(value) + "\n";
        }
        if (yaml.size() > maxFileBytes)
            return false;
    }
    if (!g_file_set_contents_full(m_path.c_str(), yaml.data(), static_cast<gssize>(yaml.size()),
                                  G_FILE_SET_CONTENTS_CONSISTENT, 0600, nullptr))
        return false;
    m_sections = std::move(next);
    return true;
}
