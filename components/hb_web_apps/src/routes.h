#pragma once

// Handlers of backup.cpp, for web_apps.cpp's table.

namespace hb::web {
class Call;
}

namespace hb::webapps {
void backupGet(hb::web::Call &c);
void restorePut(hb::web::Call &c);
}  // namespace hb::webapps
