#include <logos_test.h>

#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <unistd.h>

#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "private_notes.h"

namespace {

namespace files = std::filesystem;
namespace notes = stablecoin_module::private_notes;
using Json = nlohmann::json;

struct Folder {
    std::string path;
    Folder()
    {
        std::string name = (files::temp_directory_path() / "private-notes-XXXXXX").string();
        path = ::mkdtemp(name.data());
    }
    ~Folder()
    {
        std::error_code ignored;
        files::permissions(path, files::perms::owner_all, ignored);
        files::remove_all(path, ignored);
    }
    notes::Notes of(const std::string& program = "program", const std::string& chain = "b552cb") const
    {
        return notes::Notes(path, program, chain);
    }
    int filesLike(const std::string& part) const
    {
        int found = 0;
        for (const auto& entry : files::directory_iterator(path))
            found += entry.path().filename().string().find(part) != std::string::npos;
        return found;
    }
};

void write(const std::string& path, const std::string& text) { std::ofstream(path, std::ios::binary | std::ios::trunc) << text; }
std::string textOf(const std::string& path)
{
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}
std::string joined(const std::vector<std::string>& ids)
{
    std::string all;
    for (const auto& id : ids) all += id + " ";
    return all;
}

}  // namespace

LOGOS_TEST(notes_come_back_as_they_were_written) {
    const Folder folder;
    LOGOS_ASSERT(folder.of().read().positions.empty() && folder.of().read().error.empty() && !folder.of().read().lost);
    LOGOS_ASSERT_EQ(folder.of().save("owner", {{"till", "t"}, {"back", "b"}}), std::string());
    LOGOS_ASSERT_EQ(folder.of().save("other", {{"till", "u"}}), std::string());
    LOGOS_ASSERT_EQ(folder.of().keep(notes::FORMER, {"a", "b", "a"}), std::string());
    LOGOS_ASSERT_EQ(folder.of().keep(notes::PUBLIC, {"c"}), std::string());
    LOGOS_ASSERT_EQ(folder.of().keep(notes::FORMER, {"d"}, {"b"}), std::string());
    const auto read = folder.of().read();
    LOGOS_ASSERT_EQ(read.positions.at("owner").at("back"), Json("b"));
    LOGOS_ASSERT_EQ(joined(read.former), std::string("a d "));
    LOGOS_ASSERT_EQ(joined(read.opened), std::string("c "));
    LOGOS_ASSERT_EQ(folder.of().save("owner", Json::object()), std::string());
    LOGOS_ASSERT(!folder.of().read().positions.contains("owner") && folder.of().read().positions.contains("other"));
}

LOGOS_TEST(each_program_and_chain_has_its_own_notes) {
    const Folder folder;
    folder.of().save("owner", {{"till", "t"}});
    LOGOS_ASSERT(folder.of("program", "77aa01").read().positions.empty());
    LOGOS_ASSERT(folder.of("another").read().positions.empty());
    // Even if two had the same file name, one isn't taken for the other.
    files::copy_file(folder.of().path(), folder.of("another").path());
    LOGOS_ASSERT(folder.of("another").read().positions.empty() && folder.of("another").read().lost);
}

LOGOS_TEST(only_the_person_can_read_the_notes) {
    const Folder folder;
    const ::mode_t before = ::umask(0);
    folder.of().save("owner", {{"till", "t"}});
    ::umask(before);
    for (const auto& entry : files::directory_iterator(folder.path)) {
        struct stat about {};
        LOGOS_ASSERT_EQ(::stat(entry.path().c_str(), &about), 0);
        LOGOS_ASSERT_EQ(int(about.st_mode & 0777), 0600);
    }
    LOGOS_ASSERT_EQ(folder.filesLike(".new"), 0);
}

// Losing notes must not look like never having had any.
LOGOS_TEST(a_damaged_file_is_kept_and_its_loss_is_remembered) {
    for (const std::string& text : {std::string("{\"version\":1,\"posit"), std::string(), std::string("[]"),
                                    std::string("{\"version\":1}"), std::string("\0\0\0", 3)}) {
        const Folder folder;
        write(folder.of().path(), text);
        LOGOS_ASSERT(folder.of().read().lost && folder.of().read().error.empty());
        LOGOS_ASSERT_EQ(textOf(folder.of().path()), text);
        LOGOS_ASSERT_EQ(folder.of().save("owner", {{"till", "t"}}), std::string());
        LOGOS_ASSERT(folder.of().read().lost && folder.of().read().positions.contains("owner"));
        LOGOS_ASSERT_EQ(folder.filesLike("damaged"), 1);
        // It is said once and for all, and the old file isn't touched again.
        LOGOS_ASSERT_EQ(folder.of().save("other", {{"till", "u"}}), std::string());
        LOGOS_ASSERT(folder.of().read().lost);
        LOGOS_ASSERT_EQ(folder.filesLike("damaged"), 1);
    }
}

LOGOS_TEST(a_file_of_a_newer_version_is_left_alone) {
    const Folder folder;
    write(folder.of().path(), R"({"version":2,"positions":{"owner":{}}})");
    LOGOS_ASSERT_EQ(folder.of().read().error, std::string("notes_newer"));
    LOGOS_ASSERT_EQ(folder.of().save("owner", {{"till", "t"}}), std::string("notes_newer"));
    LOGOS_ASSERT_EQ(textOf(folder.of().path()), std::string(R"({"version":2,"positions":{"owner":{}}})"));
}

LOGOS_TEST(what_cannot_be_read_or_written_is_said) {
    LOGOS_ASSERT_EQ(notes::Notes("", "program", "chain").read().error, std::string("notes_nowhere"));
    LOGOS_ASSERT_EQ(notes::Notes("", "program", "chain").save("owner", {{"till", "t"}}), std::string("notes_nowhere"));
    LOGOS_ASSERT_EQ(notes::Notes("/nowhere/at/all", "program", "chain").save("owner", {{"till", "t"}}), std::string("notes_not_saved"));
    // The node didn't say which chain it is on. That isn't "no notes".
    const Folder folder;
    LOGOS_ASSERT_EQ(folder.of("program", "").read().error, std::string("notes_nowhere"));
    // A folder in its place, and a link that leads elsewhere.
    files::create_directory(folder.of().path());
    LOGOS_ASSERT_EQ(folder.of().read().error, std::string("notes_unread"));
    LOGOS_ASSERT_EQ(folder.of().save("owner", {{"till", "t"}}), std::string("notes_unread"));
    write(folder.path + "/elsewhere", "{}");
    files::create_symlink(folder.path + "/elsewhere", folder.of("another").path());
    LOGOS_ASSERT_EQ(folder.of("another").save("owner", {{"till", "t"}}), std::string("notes_unread"));
    LOGOS_ASSERT_EQ(textOf(folder.path + "/elsewhere"), std::string("{}"));
}

// Two copies of Basecamp, or Basecamp and a script, on the same folder.
LOGOS_TEST(several_programs_lose_nothing_of_each_other) {
    const Folder folder;
    std::vector<pid_t> others;
    for (int copy = 0; copy < 4; ++copy) {
        const pid_t other = ::fork();
        if (other == 0) {
            bool good = true;
            for (int number = 0; number < 25; ++number)
                good &= folder.of().save(std::to_string(copy) + "-" + std::to_string(number), {{"till", "t"}}).empty();
            ::_exit(good ? 0 : 1);
        }
        others.push_back(other);
    }
    for (const pid_t other : others) {
        int status = 1;
        ::waitpid(other, &status, 0);
        LOGOS_ASSERT_EQ(status, 0);
    }
    LOGOS_ASSERT_EQ(folder.of().read().positions.size(), std::size_t(100));
}

LOGOS_TEST(a_killed_program_leaves_no_lock_and_no_half_file) {
    const Folder folder;
    folder.of().save("owner", {{"till", "t"}});
    const pid_t other = ::fork();
    if (other == 0) {
        for (int number = 0;; ++number)
            folder.of().save("other", {{"till", std::string(5000, 'x') + std::to_string(number)}});
    }
    ::usleep(200'000);
    ::kill(other, SIGKILL);
    int status = 0;
    ::waitpid(other, &status, 0);
    const auto began = std::chrono::steady_clock::now();
    LOGOS_ASSERT(!folder.of().read().lost && folder.of().read().positions.contains("owner"));
    LOGOS_ASSERT_EQ(folder.of().save("third", {{"till", "t"}}), std::string());
    LOGOS_ASSERT(std::chrono::steady_clock::now() - began < std::chrono::seconds(2));
}

LOGOS_TEST(somebody_who_waits_for_the_lock_is_told) {
    const Folder folder;
    folder.of().save("owner", {{"till", "t"}});
    const int held = ::open((folder.of().path() + ".lock").c_str(), O_RDWR);
    LOGOS_ASSERT_EQ(::flock(held, LOCK_EX), 0);
    LOGOS_ASSERT_EQ(folder.of().save("other", {{"till", "t"}}), std::string("notes_busy"));
    // Reading doesn't wait.
    LOGOS_ASSERT(folder.of().read().positions.contains("owner"));
    ::close(held);
    LOGOS_ASSERT_EQ(folder.of().save("other", {{"till", "t"}}), std::string());
}
