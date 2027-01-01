#include "private_notes.h"

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <thread>

namespace stablecoin_module::private_notes {
namespace {

using Json = nlohmann::json;
constexpr int VERSION = 1;
constexpr auto WAIT = std::chrono::seconds(5);
// Far beyond what one person's positions need. A file this long isn't ours.
constexpr std::size_t LARGEST = 16 * 1024 * 1024;

struct Open {
    int number;
    explicit Open(int file) : number(file) {}
    ~Open() { if (number >= 0) ::close(number); }
    Open(const Open&) = delete;
    Open& operator=(const Open&) = delete;
};

std::string hash(const std::string& text)
{
    // FNV-1a, only for a file name. The file says itself what it is about.
    std::uint64_t value = 14695981039346656037ull;
    for (const unsigned char byte : text)
        value = (value ^ byte) * 1099511628211ull;
    char name[17];
    std::snprintf(name, sizeof name, "%016llx", static_cast<unsigned long long>(value));
    return name;
}

// Whether there is a file, and all of its text if it can be read.
enum class Found { Nothing, Text, Unreadable };
Found textOf(const std::string& path, std::string& text)
{
    text.clear();
    const Open file(::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW));
    if (file.number < 0)
        return errno == ENOENT ? Found::Nothing : Found::Unreadable;
    char part[65536];
    while (true) {
        const ssize_t size = ::read(file.number, part, sizeof part);
        if (size < 0 && errno == EINTR)
            continue;
        if (size < 0 || text.size() > LARGEST)
            return Found::Unreadable;
        if (size == 0)
            return Found::Text;
        text.append(part, std::size_t(size));
    }
}

// The file is replaced as a whole and can be read by its owner only. A power cut leaves the old
// one or the new one.
bool replace(const std::string& path, const std::string& text)
{
    const std::string fresh = path + ".new";
    ::unlink(fresh.c_str());
    {
        const Open file(::open(fresh.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600));
        if (file.number < 0)
            return false;
        for (std::size_t done = 0; done < text.size();) {
            const ssize_t size = ::write(file.number, text.data() + done, text.size() - done);
            if (size < 0 && errno == EINTR)
                continue;
            if (size <= 0)
                return false;
            done += std::size_t(size);
        }
        if (::fsync(file.number) != 0)
            return false;
    }
    if (::rename(fresh.c_str(), path.c_str()) != 0)
        return false;
    const Open folder(::open(path.substr(0, path.rfind('/')).c_str(), O_RDONLY | O_CLOEXEC));
    if (folder.number >= 0)
        ::fsync(folder.number);
    return true;
}

bool list(const Json& document, const std::string& key, std::vector<std::string>& into)
{
    const auto found = document.find(key);
    if (found == document.end() || !found->is_array())
        return false;
    for (const Json& id : *found) {
        if (!id.is_string())
            return false;
        into.push_back(id.get<std::string>());
    }
    return true;
}

enum class Kind { Good, Damaged, Newer };
Kind parse(const std::string& text, const std::string& key, Notes::Read& into)
{
    const Json document = Json::parse(text, nullptr, false);
    if (!document.is_object() || !document.contains("version") || !document["version"].is_number_integer())
        return Kind::Damaged;
    if (document["version"].get<std::int64_t>() > VERSION)
        return Kind::Newer;
    Notes::Read read;
    const auto positions = document.find("positions"), lost = document.find("lost"), about = document.find("about");
    if (about == document.end() || *about != key || lost == document.end() || !lost->is_boolean()
        || positions == document.end() || !positions->is_object() || !list(document, FORMER, read.former)
        || !list(document, PUBLIC, read.opened)
        || !std::all_of(positions->begin(), positions->end(), [](const Json& note) { return note.is_object(); }))
        return Kind::Damaged;
    read.positions = *positions;
    read.lost = lost->get<bool>();
    into = std::move(read);
    return Kind::Good;
}

}  // namespace

Notes::Notes(const std::string& folder, const std::string& program, const std::string& network)
    : key_(program + "\n" + network)
{
    if (!folder.empty() && !program.empty() && !network.empty())
        path_ = folder + "/private-positions-" + hash(key_) + ".json";
}

Notes::Read Notes::read() const
{
    Read read;
    if (path_.empty()) {
        read.error = "notes_nowhere";
        return read;
    }
    std::string text;
    const Found found = textOf(path_, text);
    if (found == Found::Unreadable)
        read.error = "notes_unread";
    if (found != Found::Text)
        return read;
    switch (parse(text, key_, read)) {
    case Kind::Good: break;
    case Kind::Newer: read.error = "notes_newer"; break;
    // Whatever was in it, something was. The next change sets it aside.
    case Kind::Damaged: read.lost = true; break;
    }
    return read;
}

std::string Notes::change(const std::function<void(Read&)>& edit) const
{
    if (path_.empty())
        return "notes_nowhere";
    // The lock ends with the program that holds it, however that ends.
    const Open lock(::open((path_ + ".lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600));
    if (lock.number < 0)
        return "notes_not_saved";
    const auto until = std::chrono::steady_clock::now() + WAIT;
    while (::flock(lock.number, LOCK_EX | LOCK_NB) != 0) {
        if (errno != EWOULDBLOCK && errno != EINTR)
            return "notes_not_saved";
        if (std::chrono::steady_clock::now() >= until)
            return "notes_busy";
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    Read read;
    std::string text;
    const Found found = textOf(path_, text);
    if (found == Found::Unreadable)
        return "notes_unread";
    if (found == Found::Text) {
        const Kind kind = parse(text, key_, read);
        if (kind == Kind::Newer)
            return "notes_newer";
        if (kind == Kind::Damaged) {
            const auto now = std::chrono::system_clock::now().time_since_epoch().count();
            // It gets a second name and is then replaced, so that there is never no file at all.
            if (::link(path_.c_str(), (path_ + ".damaged-" + std::to_string(now)).c_str()) != 0)
                return "notes_not_saved";
            read.lost = true;
        }
    }
    edit(read);
    const Json document = {{"version", VERSION}, {"about", key_}, {"lost", read.lost}, {"positions", read.positions},
                           {FORMER, read.former}, {PUBLIC, read.opened}};
    const std::string now = document.dump(1, ' ', false, Json::error_handler_t::replace);
    return now == text || replace(path_, now) ? std::string() : "notes_not_saved";
}

std::string Notes::save(const std::string& owner, const Json& note) const
{
    return change([&](Read& read) {
        if (note.empty())
            read.positions.erase(owner);
        else
            read.positions[owner] = note;
    });
}

std::string Notes::keep(const std::string& list, const std::vector<std::string>& add,
                        const std::vector<std::string>& drop) const
{
    return change([&](Read& read) {
        std::vector<std::string>& ids = list == FORMER ? read.former : read.opened;
        ids.erase(std::remove_if(ids.begin(), ids.end(), [&](const std::string& id) {
            return std::find(drop.begin(), drop.end(), id) != drop.end();
        }), ids.end());
        for (const std::string& id : add)
            if (std::find(ids.begin(), ids.end(), id) == ids.end())
                ids.push_back(id);
    });
}

}  // namespace stablecoin_module::private_notes
