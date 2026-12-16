#include "Settings.h"
#include <glib.h>
#include <cstdlib>
#include <filesystem>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(#expr); } while (false)

void testSettings(const fs::path &directory)
{
    Settings first("test.yaml"), second("test.yaml");
    CHECK(first.update("alpha", {{"zoom", 2}}));
    CHECK(second.update("beta", {{"gain", 3}}));
    CHECK(first.update("beta", {{"zoom", 4}}));
    CHECK(second.rename("beta", "Sam's preset"));
    Settings saved("test.yaml");
    CHECK(saved.get("alpha").at("zoom") == 2);
    CHECK(saved.get("beta").at("gain") == 3);
    CHECK(saved.get("beta").at("zoom") == 4);
    CHECK(first.put("beta", {{"gain", 6}}));
    CHECK(first.name("beta") == "Sam's preset");
    CHECK(first.get("beta").size() == 1);

    const auto file = directory / "test.yaml";
    struct stat info{};
    CHECK(stat(file.c_str(), &info) == 0 && (info.st_mode & 0777u) == 0600);
    const int lock = open((directory / "test.yaml.lock").c_str(), O_RDWR | O_CLOEXEC);
    CHECK(lock >= 0 && flock(lock, LOCK_EX | LOCK_NB) == 0);
    CHECK(!first.put("beta", {}));
    CHECK(close(lock) == 0);
    CHECK(!first.update("beta", {{"name", 1}}));
    CHECK(!first.rename("beta", "bad\nlabel"));
    CHECK(!first.update("invalid section", {}));
    CHECK(Settings("test.yaml").get("beta").at("gain") == 6);

    for (const auto &bad : {"broken: [", "a: {}\na: {}", "a: {}\n---\nb: {}"}) {
        std::ofstream(file) << bad;
        CHECK(!Settings("test.yaml").valid());
        CHECK(!first.put("beta", {}));
        CHECK(fs::file_size(file) == std::string(bad).size());
    }
    fs::resize_file(file, 1024 * 1024 + 1);
    CHECK(!first.rename("beta", "new"));
    CHECK(fs::file_size(file) == 1024 * 1024 + 1);
    fs::create_symlink(file, directory / "other.yaml.lock");
    CHECK(!Settings("other.yaml").update("alpha", {{"gain", 1}}));
}

bool writeKeys(const std::string &prefix)
{
    Settings writer("shared.yaml");
    for (int i = 0; i < 20; ++i)
        if (!writer.update("camera", {{prefix + std::to_string(i), i}}))
            return false;
    return true;
}

void testWriters()
{
    const auto child = fork();
    CHECK(child >= 0);
    if (child == 0)
        _exit(writeKeys("child") ? 0 : 1);
    const bool ok = writeKeys("parent");
    int status = 0;
    CHECK(waitpid(child, &status, 0) == child);
    CHECK(ok && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    CHECK(Settings("shared.yaml").get("camera").size() == 40);
}

int main()
{
    char home[] = "/tmp/obsbot-settings-XXXXXX";
    if (!mkdtemp(home))
        return 1;
    int result = 0;
    try {
        CHECK(g_setenv("HOME", home, TRUE));
        CHECK(fs::path(g_get_home_dir()) == home);
        testSettings(fs::path(home) / ".config/OBSBot-Control");
        testWriters();
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        result = 1;
    }
    fs::remove_all(home);
    return result;
}
