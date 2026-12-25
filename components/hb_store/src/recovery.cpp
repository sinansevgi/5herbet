// Pure: no ESP-IDF (tests/ compiles this file on the host).

#include <algorithm>

#include "hb_store_recovery.h"

namespace hb::store {

std::vector<RecoveryAction> recoveryActions(const std::vector<std::string> &names)
{
    static const std::string kTmp = ".tmp";
    std::vector<RecoveryAction> out;
    for (const std::string &n : names) {
        if (n.size() <= kTmp.size() || n.compare(n.size() - kTmp.size(), kTmp.size(), kTmp) != 0) continue;
        std::string target = n.substr(0, n.size() - kTmp.size());
        const bool exists = std::find(names.begin(), names.end(), target) != names.end();
        out.push_back({exists ? RecoveryAction::DeleteTmp : RecoveryAction::PromoteTmp, n, std::move(target)});
    }
    return out;
}

}  // namespace hb::store
