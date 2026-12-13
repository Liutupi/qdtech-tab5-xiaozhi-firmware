#include "tab5_sd.h"

#include <atomic>
#include <mutex>

#include <driver/sdmmc_host.h>
#include <esp_log.h>
#include <esp_lvgl_port.h>
#include <esp_vfs_fat.h>
#include <sd_protocol_defs.h>
#include <sd_pwr_ctrl_by_on_chip_ldo.h>
#include <sdmmc_cmd.h>
#include <stdio.h>
#include <sys/stat.h>

#ifdef LV_LVGL_H_INCLUDE_SIMPLE
#include "lvgl.h"
#else
#include "lvgl/lvgl.h"
#endif

#define TAG "Tab5Sd"
#define TAB5_SD_MOUNT "/sdcard"

// M5Stack Tab5 microSD: SDMMC 4-bit on slot 0.
// Slot 1 is occupied by C6 Wi-Fi over SDIO (esp_hosted) — never use it.
// SD card I/O power is LDO_VO4 (must be enabled before card init, else CMD0
// times out with ESP_ERR_TIMEOUT).
#define TAB5_SD_LDO_CHAN 4

// ESP32-P4 has only ONE SDMMC host controller (SDMMC_LL_HOST_CTLR_NUMS == 1).
// ESP-Hosted (C6 Wi-Fi over SDIO) already calls sdmmc_host_init() and claims it.
// A second sdmmc_host_init() from esp_vfs_fat_sdmmc_mount fails with
// ESP_ERR_NOT_FOUND ("no available sd host controller") — ESP-IDF issue 16233.
// Attach to the existing controller. Mount failures must release slot 0 so
// a retry can attach it again, without disconnecting Wi-Fi on slot 1.
static esp_err_t SdHostInitDummy() {
    return ESP_OK;
}
static esp_err_t SdHostDeinitSlot(int slot) {
    if (slot != SDMMC_HOST_SLOT_0)
        return ESP_ERR_INVALID_ARG;
    return sdmmc_host_deinit_slot(slot);
}

static esp_err_t SdCardTransaction(int slot, sdmmc_command_t* cmd) {
    // Keep another SD file operation from starting between the failed read and CMD12.
    // The Wi-Fi coprocessor uses its own host callback on slot 1.
    static std::mutex card_mutex;
    std::lock_guard<std::mutex> guard(card_mutex);
    const bool multiblock = cmd->opcode == MMC_READ_BLOCK_MULTIPLE;
    if (!multiblock && cmd->opcode != MMC_READ_BLOCK_SINGLE)
        return sdmmc_host_do_transaction(slot, cmd);

    const sdmmc_command_t request = *cmd;
    for (unsigned attempt = 0;; ++attempt) {
        const esp_err_t result = sdmmc_host_do_transaction(slot, cmd);
        const esp_err_t error = result == ESP_OK ? cmd->error : result;
        if (error != ESP_ERR_TIMEOUT && error != ESP_ERR_INVALID_CRC)
            return result;
        if (multiblock) {
            // A failed CMD18 can leave the card in DATA, including on the final attempt.
            sdmmc_command_t stop{};
            stop.opcode = MMC_STOP_TRANSMISSION;
            stop.flags = SCF_CMD_AC | SCF_RSP_R1B | SCF_WAIT_BUSY;
            stop.timeout_ms = 100;
            const esp_err_t sent = sdmmc_host_do_transaction(slot, &stop);
            const esp_err_t stopped = sent == ESP_OK ? stop.error : sent;
            ESP_LOGW(TAG, "Stopping interrupted SD read (%s): %s", esp_err_to_name(error),
                     esp_err_to_name(stopped));
            if (stopped != ESP_OK)
                return result;
        }
        if (attempt != 0)
            return result;
        // A successful reread here avoids latching a transient error into the open FAT file.
        *cmd = request;
    }
}

static sdmmc_card_t* s_card = nullptr;
static sd_pwr_ctrl_handle_t s_pwr = nullptr;
static std::atomic<bool> s_ready{false};
static std::mutex s_mount_mutex;
static lv_fs_drv_t s_fs_drv;

static void* FsOpen(lv_fs_drv_t* drv, const char* path, lv_fs_mode_t mode) {
    (void)drv;
    char full[256];
    snprintf(full, sizeof(full), "%s/%s", TAB5_SD_MOUNT, path);
    const char* m = (mode & LV_FS_MODE_WR) ? "wb" : "rb";
    return fopen(full, m);
}

static lv_fs_res_t FsClose(lv_fs_drv_t* drv, void* file) {
    (void)drv;
    fclose(static_cast<FILE*>(file));
    return LV_FS_RES_OK;
}

static lv_fs_res_t FsRead(lv_fs_drv_t* drv, void* file, void* buf, uint32_t btr, uint32_t* br) {
    (void)drv;
    *br = fread(buf, 1, btr, static_cast<FILE*>(file));
    return LV_FS_RES_OK;
}

static lv_fs_res_t FsSeek(lv_fs_drv_t* drv, void* file, uint32_t pos, lv_fs_whence_t whence) {
    (void)drv;
    int w = SEEK_SET;
    if (whence == LV_FS_SEEK_CUR) w = SEEK_CUR;
    else if (whence == LV_FS_SEEK_END) w = SEEK_END;
    return fseek(static_cast<FILE*>(file), pos, w) == 0 ? LV_FS_RES_OK : LV_FS_RES_UNKNOWN;
}

static lv_fs_res_t FsTell(lv_fs_drv_t* drv, void* file, uint32_t* pos) {
    (void)drv;
    *pos = ftell(static_cast<FILE*>(file));
    return LV_FS_RES_OK;
}

static void RegisterLvglFs() {
    lv_fs_drv_init(&s_fs_drv);
    s_fs_drv.letter = 'S';
    s_fs_drv.cache_size = 0;
    s_fs_drv.open_cb = FsOpen;
    s_fs_drv.close_cb = FsClose;
    s_fs_drv.read_cb = FsRead;
    s_fs_drv.seek_cb = FsSeek;
    s_fs_drv.tell_cb = FsTell;
    lv_fs_drv_register(&s_fs_drv);
}

bool Tab5SdMountAndRegisterFs(bool conservative) {
    std::lock_guard<std::mutex> guard(s_mount_mutex);
    if (s_ready) {
        return true;
    }

    // Match M5Tab5-UserDemo bsp_sdcard_init() + host_sdcard_with_hosted:
    // SDMMC slot 0, LDO_VO4 supplies SDMMC IO / card power.
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.slot = SDMMC_HOST_SLOT_0;
    // Match the C6 clock on the shared P4 host. Persistent CRC failures
    // at both 20 and 10 MHz in four-bit mode require a narrower data bus.
    host.max_freq_khz = conservative ? SDMMC_FREQ_DEFAULT / 2 : SDMMC_FREQ_DEFAULT;
    host.flags &= ~SDMMC_HOST_FLAG_4BIT;
    host.do_transaction = SdCardTransaction;
    // Reuse the controller ESP-Hosted already created (see comment above).
    host.init = SdHostInitDummy;
    host.flags |= SDMMC_HOST_FLAG_DEINIT_ARG;
    host.deinit_p = SdHostDeinitSlot;

    if (s_pwr == nullptr) {
        sd_pwr_ctrl_ldo_config_t ldo_config = {
            .ldo_chan_id = TAB5_SD_LDO_CHAN,
        };
        esp_err_t err = sd_pwr_ctrl_new_on_chip_ldo(&ldo_config, &s_pwr);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "LDO_VO4 (chan %d) power ctrl failed: %s", TAB5_SD_LDO_CHAN,
                     esp_err_to_name(err));
            return false;
        }
        ESP_LOGI(TAG, "SD IO power on LDO_VO%d (3.3V)", TAB5_SD_LDO_CHAN);
    }
    host.pwr_ctrl_handle = s_pwr;

    // P4 defaults already map CLK=43 CMD=44 D0-D3=39-42; set width + pins
    // explicitly so a future IDF default change cannot silently break us.
    sdmmc_slot_config_t slot_config = SDMMC_SLOT_CONFIG_DEFAULT();
    slot_config.width = 1;
    slot_config.clk = GPIO_NUM_43;
    slot_config.cmd = GPIO_NUM_44;
    slot_config.d0 = GPIO_NUM_39;
    slot_config.d1 = GPIO_NUM_40;
    slot_config.d2 = GPIO_NUM_41;
    slot_config.d3 = GPIO_NUM_42;
    slot_config.cd = SDMMC_SLOT_NO_CD;
    slot_config.wp = SDMMC_SLOT_NO_WP;
    slot_config.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;

    esp_vfs_fat_sdmmc_mount_config_t mount_config = {
        .format_if_mount_failed = false,
        .max_files = 8,
        .allocation_unit_size = 16 * 1024,
    };

    ESP_LOGI(TAG, "Mounting SDMMC slot0 at %s (%u-bit, %d kHz; CLK=%d CMD=%d)", TAB5_SD_MOUNT,
             unsigned(slot_config.width), host.max_freq_khz, int(slot_config.clk),
             int(slot_config.cmd));

    esp_err_t err = esp_vfs_fat_sdmmc_mount(TAB5_SD_MOUNT, &host, &slot_config, &mount_config,
                                            &s_card);
    if (err != ESP_OK) {
        if (err == ESP_FAIL) {
            ESP_LOGE(TAG, "FAT mount failed (no partition / wrong format)");
        } else {
            ESP_LOGE(TAG, "SD card init failed (%s) — check card seated and LDO_VO4",
                     esp_err_to_name(err));
        }
        return false;
    }

    sdmmc_card_print_info(stdout, s_card);

    lvgl_port_lock(0);
    RegisterLvglFs();
    lvgl_port_unlock();
    s_ready = true;
    ESP_LOGI(TAG, "SD mounted at %s, LVGL FS 'S' ready", TAB5_SD_MOUNT);
    return true;
}

bool Tab5SdReady() {
    return s_ready;
}
