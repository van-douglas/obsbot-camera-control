#include "Settings.h"
#include <glib.h>
#include <yaml.h>
#include <charconv>
#include <memory>

namespace {

bool identifier(const std::string &name)
{
    return !name.empty() && g_ascii_isalpha(name.front()) &&
           name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") == std::string::npos;
}

bool readMapping(yaml_document_t &doc, yaml_node_t *node, std::map<std::string, yaml_node_t *> &items)
{
    if (!node || node->type != YAML_MAPPING_NODE)
        return false;
    for (auto *pair = node->data.mapping.pairs.start; pair != node->data.mapping.pairs.top; ++pair) {
        auto *key = yaml_document_get_node(&doc, pair->key);
        if (!key || key->type != YAML_SCALAR_NODE)
            return false;
        std::string name(reinterpret_cast<char *>(key->data.scalar.value), key->data.scalar.length);
        if (!identifier(name) || !items.emplace(name, yaml_document_get_node(&doc, pair->value)).second)
            return false;
    }
    return true;
}

} // namespace

Settings::Settings(const char *filename)
    : m_path(std::string(g_get_home_dir()) + "/.config/OBSBot-Control/" + filename), m_valid(load())
{
}

bool Settings::load()
{
    g_autofree char *data = nullptr;
    g_autoptr(GError) error = nullptr;
    gsize length = 0;
    if (!g_file_get_contents(m_path.c_str(), &data, &length, &error))
        return g_error_matches(error, G_FILE_ERROR, G_FILE_ERROR_NOENT);
    yaml_parser_t parser;
    if (!yaml_parser_initialize(&parser))
        return false;
    std::unique_ptr<yaml_parser_t, decltype(&yaml_parser_delete)> cleanup(&parser, yaml_parser_delete);
    yaml_parser_set_input_string(&parser, reinterpret_cast<unsigned char *>(data), length);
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
            if (!value || value->type != YAML_SCALAR_NODE)
                return false;
            const auto *first = reinterpret_cast<const char *>(value->data.scalar.value);
            const auto *end = first + value->data.scalar.length;
            int number;
            const auto result = std::from_chars(first, end, number);
            if (result.ec != std::errc() || result.ptr != end)
                return false;
            m_sections[section][key] = number;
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
    return m_valid && it != m_sections.end() ? it->second : empty;
}

bool Settings::update(const std::string &section, const Values &changes)
{
    auto merged = get(section);
    for (const auto &[key, value] : changes)
        merged[key] = value;
    return put(section, merged);
}

bool Settings::put(const std::string &section, const Values &values)
{
    if (!m_valid || !identifier(section))
        return false;
    auto next = m_sections;
    if (values.empty())
        next.erase(section);
    else
        next[section] = values;

    // The schema only permits identifier keys and decimal integers.
    std::string yaml = next.empty() ? "{}\n" : "";
    for (const auto &[name, entries] : next) {
        yaml += name + ":\n";
        for (const auto &[key, value] : entries) {
            if (!identifier(key))
                return false;
            yaml += "  " + key + ": " + std::to_string(value) + "\n";
        }
    }
    g_autofree char *directory = g_path_get_dirname(m_path.c_str());
    if (g_mkdir_with_parents(directory, 0700) != 0 ||
        !g_file_set_contents_full(m_path.c_str(), yaml.data(), yaml.size(), G_FILE_SET_CONTENTS_CONSISTENT, 0600, nullptr))
        return false;
    m_sections = std::move(next);
    return true;
}
