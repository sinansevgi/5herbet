// Platform: point cJSON at PSRAM (LESSONS E28 — one small allocation per value
// would otherwise drain internal SRAM).

#include "esp_heap_caps.h"
#include "hb_json.h"

namespace hb::json {

static void *psramMalloc(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM); }
static void psramFree(void *p) { heap_caps_free(p); }

void initPsram()
{
    cJSON_Hooks hooks = {psramMalloc, psramFree};
    cJSON_InitHooks(&hooks);
}

}  // namespace hb::json
