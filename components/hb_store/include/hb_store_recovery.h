#pragma once

// The boot-time recovery decision (LESSONS C17). Pure: no ESP-IDF.
//
// A write is: <name>.tmp, fsync, remove <name>, rename .tmp -> <name>.
// A power cut can leave <name>.tmp behind:
//   - <name> exists  -> the cut came before the remove: <name> is good, the
//                       .tmp may be partial -> delete the .tmp;
//   - <name> missing -> the cut came between remove and rename: the .tmp was
//                       fsynced whole -> promote it.

#include <string>
#include <vector>

namespace hb::store {

struct RecoveryAction {
    enum Kind { DeleteTmp, PromoteTmp } kind;
    std::string tmp;     // "x.json.tmp"
    std::string target;  // "x.json"
};

// `names`: the plain file names in one directory.
std::vector<RecoveryAction> recoveryActions(const std::vector<std::string> &names);

}  // namespace hb::store
