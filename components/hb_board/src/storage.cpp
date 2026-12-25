#include "hb_board.h"

#include <dirent.h>

#include "driver/sdmmc_host.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"
#include "wear_levelling.h"
#include "diskio_impl.h"
#include "diskio_sdmmc.h"
#include "ff.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"


namespace hb::board {

static const char *TAG = "sd";

static sdmmc_card_t *s_card = nullptr;
static CardState s_state = CardState::None;
static wl_handle_t s_wl = WL_INVALID_HANDLE;       // the Tab5's memory in the card's place
static wl_handle_t s_wlAside = WL_INVALID_HANDLE;  // beside the card

// Tab5 microSD: SDMMC slot 0, 4-bit (HARDWARE.md §2). Slot 1 is the C6's and
// is never touched from here (LESSONS C16).
constexpr gpio_num_t kClk = GPIO_NUM_43, kCmd = GPIO_NUM_44;
constexpr gpio_num_t kD0 = GPIO_NUM_39, kD1 = GPIO_NUM_40, kD2 = GPIO_NUM_41, kD3 = GPIO_NUM_42;

static uint8_t logPartitions();
static void mountHome(uint8_t type2);

// ---- One card, one command sequence at a time ------------------------------
// The card holds two FatFs volumes (partition 1 at /sd, partition 2 at
// /sd/Home), each with its own FatFs lock. The SDMMC host serialises single
// commands only: IDF's sdmmc_write_sectors() sends the write, then polls
// SEND_STATUS until the card leaves its programming state, as separate
// requests. A read from the other volume slipped in between reaches a card
// still programming and fails with 0x107, status 0x400e00 (DECISIONS
// 2026-12-20 "SD: one lock for the card"). So every disk call of both volumes
// goes through this driver, which holds one mutex for the whole sequence and
// then calls the same IDF sdmmc functions diskio_sdmmc.c does.
static SemaphoreHandle_t s_cardLock = nullptr;
static StaticSemaphore_t s_cardLockBuf;

struct CardLock {
    CardLock() { xSemaphoreTake(s_cardLock, portMAX_DELAY); }
    ~CardLock() { xSemaphoreGive(s_cardLock); }
    CardLock(const CardLock &) = delete;
    CardLock &operator=(const CardLock &) = delete;
};

static DSTATUS diskInit(BYTE)
{
    CardLock l;
    const esp_err_t err = sdmmc_get_status(s_card);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "card status failed (0x%x)", err);
        return STA_NOINIT;
    }
    return 0;
}

// As IDF's default (the per-call status check is off): FatFs asks this before
// every operation, and a card command each time would only cost time.
static DSTATUS diskStatus(BYTE) { return 0; }

static DRESULT diskRead(BYTE, BYTE *buff, DWORD sector, UINT count)
{
    CardLock l;
    const esp_err_t err = sdmmc_read_sectors(s_card, buff, sector, count);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "read of %u sectors at %u failed (0x%x)", (unsigned)count, (unsigned)sector, err);
        return RES_ERROR;
    }
    return RES_OK;
}

static DRESULT diskWrite(BYTE, const BYTE *buff, DWORD sector, UINT count)
{
    CardLock l;
    const esp_err_t err = sdmmc_write_sectors(s_card, buff, sector, count);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "write of %u sectors at %u failed (0x%x)", (unsigned)count, (unsigned)sector, err);
        return RES_ERROR;
    }
    return RES_OK;
}

static DRESULT diskIoctl(BYTE, BYTE cmd, void *buff)
{
    switch (cmd) {
        case CTRL_SYNC:
            return RES_OK;  // every write above has finished programming
        case GET_SECTOR_COUNT:
            *static_cast<DWORD *>(buff) = s_card->csd.capacity;
            return RES_OK;
        case GET_SECTOR_SIZE:
            *static_cast<WORD *>(buff) = s_card->csd.sector_size;
            return RES_OK;
#if FF_USE_TRIM
        case CTRL_TRIM: {
            // Only MMC can trim (sdmmc_can_trim); a microSD card answers no and
            // FatFs carries on, as with IDF's driver.
            if (sdmmc_can_trim(s_card) != ESP_OK) return RES_PARERR;
            const DWORD *range = static_cast<const DWORD *>(buff);
            CardLock l;
            const sdmmc_erase_arg_t arg = sdmmc_can_discard(s_card) == ESP_OK ? SDMMC_DISCARD_ARG : SDMMC_ERASE_ARG;
            return sdmmc_erase_sectors(s_card, range[0], range[1] - range[0] + 1, arg) == ESP_OK ? RES_OK : RES_ERROR;
        }
#endif
        default:
            return RES_ERROR;
    }
}

static const ff_diskio_impl_t kLockedDisk = {
    .init = &diskInit,
    .status = &diskStatus,
    .read = &diskRead,
    .write = &diskWrite,
    .ioctl = &diskIoctl,
};

// Puts drive `pdrv` (already registered by IDF, so ff_diskio_get_pdrv_card and
// the unmount still find the card) on the locked driver. Called while nothing
// else uses the card: at boot, before any other task opens a file.
static void useLockedDisk(BYTE pdrv)
{
    if (s_cardLock == nullptr) s_cardLock = xSemaphoreCreateMutexStatic(&s_cardLockBuf);
    ff_diskio_register(pdrv, &kLockedDisk);
}

static esp_err_t tryMount(int freqKhz, bool format)
{
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.slot = SDMMC_HOST_SLOT_0;
    host.max_freq_khz = freqKhz;
    // The card rail is a board regulator. Acquiring the on-chip LDO (channel 4)
    // — even creating the handle — drives it to 0 V and every ACMD41 times out
    // as if no card were present (LESSONS C15). No handle, ever.
    host.pwr_ctrl_handle = nullptr;

    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = 4;
    slot.clk = kClk;
    slot.cmd = kCmd;
    slot.d0 = kD0;
    slot.d1 = kD1;
    slot.d2 = kD2;
    slot.d3 = kD3;

    esp_vfs_fat_sdmmc_mount_config_t mount = {};
    mount.format_if_mount_failed = format;  // only when the user asked: Prepare card
    mount.max_files = 8;
    mount.allocation_unit_size = 16 * 1024;
    return esp_vfs_fat_sdmmc_mount(kSdMountPoint, &host, &slot, &mount, &s_card);
}

static esp_err_t mountInternal(const char *at, wl_handle_t *h)
{
    esp_vfs_fat_mount_config_t mount = {};
    mount.format_if_mount_failed = true;  // empty on the first start
    mount.max_files = 8;
    mount.allocation_unit_size = 4096;
    return esp_vfs_fat_spiflash_mount_rw_wl(at, "store", &mount, h);
}

esp_err_t mountInternalAside() { return mountInternal(kInternalMountPoint, &s_wlAside); }

void unmountInternalAside()
{
    if (s_wlAside == WL_INVALID_HANDLE) return;
    esp_vfs_fat_spiflash_unmount_rw_wl(kInternalMountPoint, s_wlAside);
    s_wlAside = WL_INVALID_HANDLE;
}

static esp_err_t mountCard(bool prepare)
{
    if (s_card != nullptr) return ESP_OK;

    // A short ladder: 40 MHz, then 20 MHz. A missing card is a normal state
    // (PROJECT.md §1, principle 6), so long retries buy nothing.
    const int freqs[] = {SDMMC_FREQ_HIGHSPEED, SDMMC_FREQ_DEFAULT};
    esp_err_t err = ESP_FAIL;
    for (int f : freqs) {
        err = tryMount(f, false);
        if (err == ESP_OK) break;
        // ESP_FAIL is FatFs finding no file system; a missing card is a timeout.
        if (err == ESP_FAIL) s_state = CardState::Unreadable;
        ESP_LOGW(TAG, "mount at %d kHz failed: %s", f, esp_err_to_name(err));
        s_card = nullptr;
    }
    // Only when no speed could read it: a passing read error must not erase a card.
    if (err == ESP_FAIL && prepare) {
        ESP_LOGW(TAG, "preparing the card: formatting it");
        err = tryMount(SDMMC_FREQ_DEFAULT, true);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "no card mounted (%s)", s_state == CardState::Unreadable ? "one is there, not readable" : "none there");
        return err;
    }
    s_state = CardState::Ready;
    useLockedDisk(ff_diskio_get_pdrv_card(s_card));

    uint64_t total = 0, free = 0;
    esp_vfs_fat_info(kSdMountPoint, &total, &free);
    int entries = 0;
    if (DIR *d = opendir(kSdMountPoint)) {
        while (readdir(d) != nullptr) ++entries;
        closedir(d);
    }
    ESP_LOGI(TAG, "mounted %s: \"%s\" %s, %u-bit at %d kHz, %u MB, %u MB free, %d root entries",
             kSdMountPoint, s_card->cid.name, (s_card->ocr & (1u << 30)) ? "SDHC/SDXC" : "SDSC",
             (unsigned)(1u << s_card->log_bus_width),
             (int)s_card->real_freq_khz, (unsigned)(total / (1024 * 1024)), (unsigned)(free / (1024 * 1024)),
             entries);
    mountHome(logPartitions());
    return ESP_OK;
}

esp_err_t mountStorage(bool prepare)
{
    if (mountCard(prepare) == ESP_OK) return ESP_OK;
    const esp_err_t err = mountInternal(kSdMountPoint, &s_wl);
    if (err != ESP_OK) {
        s_wl = WL_INVALID_HANDLE;
        ESP_LOGE(TAG, "the Tab5's memory did not mount: %s", esp_err_to_name(err));
        return err;
    }
    uint64_t total = 0, free = 0;
    esp_vfs_fat_info(kSdMountPoint, &total, &free);
    ESP_LOGI(TAG, "files are in the Tab5's memory: %u KB, %u KB free", (unsigned)(total / 1024), (unsigned)(free / 1024));
    return ESP_OK;
}

CardState cardState() { return s_state; }
bool onInternal() { return s_wl != WL_INVALID_HANDLE; }

// The card's MBR partition table, logged once (read only): which partitions
// exist and their type, so a second (user) partition is visible in the log.
// Returns partition 2's type (0 when there is none).
static uint8_t logPartitions()
{
    uint8_t type2 = 0;
    uint8_t *mbr = static_cast<uint8_t *>(heap_caps_malloc(512, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
    if (mbr == nullptr) return 0;
    esp_err_t rd;
    {
        CardLock l;
        rd = sdmmc_read_sectors(s_card, mbr, 0, 1);
    }
    if (rd == ESP_OK && mbr[510] == 0x55 && mbr[511] == 0xAA) {
        for (int i = 0; i < 4; ++i) {
            const uint8_t *e = mbr + 446 + i * 16;
            const uint32_t start = e[8] | e[9] << 8 | e[10] << 16 | (uint32_t)e[11] << 24;
            const uint32_t count = e[12] | e[13] << 8 | e[14] << 16 | (uint32_t)e[15] << 24;
            if (e[4] == 0) continue;
            if (i == 1) type2 = e[4];
            // 0x0B/0x0C FAT32, 0x06/0x0E FAT16, 0x07 exFAT/NTFS, 0xEE GPT
            ESP_LOGI(TAG, "card partition %d: type 0x%02x, start %u, %u MB", i + 1, (unsigned)e[4], (unsigned)start,
                     (unsigned)(count / 2048));
        }
    } else {
        ESP_LOGI(TAG, "card: no MBR partition table (a whole-card file system)");
    }
    heap_caps_free(mbr);
    return type2;
}

static FATFS *s_homeFs = nullptr;
static char s_sdDrive[3] = "0:";
static char s_homeDrive[3] = "";

// Partition 2 as a FatFs volume of its own at kSdHomeMountPoint: the card is
// registered a second time as another physical drive, on the same locked
// driver as partition 1 (the host serialises single commands, not sequences),
// its volume forced to partition 2. ESP-IDF's VFS picks
// the longest matching prefix, so /sd/Home/... reaches it and every other
// /sd/... path partition 1. Partition 1's own /Home is then hidden, not touched.
static void mountHome(uint8_t type2)
{
    const bool fat = type2 == 0x0B || type2 == 0x0C || type2 == 0x06 || type2 == 0x0E || type2 == 0x04;
    if (!fat) {
        if (type2 != 0) ESP_LOGW(TAG, "card partition 2 is type 0x%02x, not FAT: Home stays on partition 1", (unsigned)type2);
        return;
    }
    BYTE pdrv = FF_DRV_NOT_USED;
    if (ff_diskio_get_drive(&pdrv) != ESP_OK || pdrv == FF_DRV_NOT_USED) {
        ESP_LOGW(TAG, "no FatFs drive left for partition 2: Home stays on partition 1");
        return;
    }
    ff_diskio_register_sdmmc(pdrv, s_card);
    useLockedDisk(pdrv);
    VolToPart[pdrv] = {pdrv, 2};
    char drv[3] = {(char)('0' + pdrv), ':', 0};
    esp_vfs_fat_conf_t conf = {kSdHomeMountPoint, drv, 8};
    FATFS *fs = nullptr;
    if (esp_vfs_fat_register_cfg(&conf, &fs) != ESP_OK) {
        ff_diskio_unregister(pdrv);
        VolToPart[pdrv] = {pdrv, 0};
        ESP_LOGW(TAG, "could not register %s: Home stays on partition 1", kSdHomeMountPoint);
        return;
    }
    const FRESULT r = f_mount(fs, drv, 1);
    if (r != FR_OK) {
        esp_vfs_fat_unregister_path(kSdHomeMountPoint);
        ff_diskio_unregister(pdrv);
        VolToPart[pdrv] = {pdrv, 0};
        ESP_LOGW(TAG, "partition 2 did not mount (%d): Home stays on partition 1", (int)r);
        return;
    }
    s_homeFs = fs;
    memcpy(s_homeDrive, drv, sizeof drv);
    s_sdDrive[0] = (char)('0' + ff_diskio_get_pdrv_card(s_card));  // partition 1 (registered first)
    uint64_t total = 0, free = 0;
    esp_vfs_fat_info(kSdHomeMountPoint, &total, &free);
    ESP_LOGI(TAG, "Home: partition 2 at %s (drive %s), %u MB, %u MB free", kSdHomeMountPoint, drv,
             (unsigned)(total / (1024 * 1024)), (unsigned)(free / (1024 * 1024)));
}

bool sdMounted() { return s_card != nullptr || onInternal(); }
bool homeOnOwnPartition() { return s_homeFs != nullptr; }
const char *homeVolume() { return s_homeFs != nullptr ? kSdHomeMountPoint : kSdMountPoint; }
const char *sdDrive() { return s_sdDrive; }
const char *homeDrive() { return s_homeDrive; }

}  // namespace hb::board
