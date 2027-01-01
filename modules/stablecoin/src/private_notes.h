#pragma once

#include <functional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

// What this device remembers about positions paid for from private accounts: for each owner which
// till and which private accounts belong to it, and which step was being proven. Accounts only,
// never a phrase, a key or a password.
//
// The notes are a help and not the record. Everything they say about money is asked of the chain
// again, and without them a position is found all the same. Then it is called "may be private".
//
// One file for a program on a chain, in the module's own folder. The chain is named by itself and not
// by the address of a node, so that the notes are there whichever node is asked. Notes of several
// wallets share the file: an account that isn't the open wallet's is left alone and never shown.
namespace stablecoin_module::private_notes {

// Lists of accounts that outlive a position.
inline const std::string FORMER = "former";  // public accounts of private positions, for good
inline const std::string PUBLIC = "public";  // those the person agreed to use in public

class Notes {
public:
    // `folder` is empty where the module was given none, `chain` where no node said which it is. Then
    // nothing can be noted, and read() says so rather than that there are none.
    Notes(const std::string& folder, const std::string& program, const std::string& chain);

    struct Read {
        nlohmann::json positions = nlohmann::json::object();  // by owner
        std::vector<std::string> former;
        std::vector<std::string> opened;
        // Notes were lost here once, so that a missing note means nothing.
        bool lost = false;
        // notes_nowhere, notes_unread or notes_newer. Then the rest is empty and proves nothing.
        std::string error;
    };
    Read read() const;

    // Changes the notes as a whole, or not at all: no second copy can come in between. Answers
    // with an error as above, or notes_busy, notes_not_saved. A damaged file is set aside and kept
    // under another name, and the new one says that notes were lost.
    std::string change(const std::function<void(Read&)>& edit) const;

    // One position. An empty note takes it away.
    std::string save(const std::string& owner, const nlohmann::json& note) const;
    std::string keep(const std::string& list, const std::vector<std::string>& add,
                     const std::vector<std::string>& drop = {}) const;

    const std::string& path() const { return path_; }

private:
    std::string path_;
    std::string key_;
};

}  // namespace stablecoin_module::private_notes
