#ifdef ANTMAN_ES3C35P
#include <esp_app_desc.h>
#include <esp_idf_version.h>
#include <sdkconfig.h>

#define ANTMAN_STRINGIFY_IMPL(value) #value
#define ANTMAN_STRINGIFY(value) ANTMAN_STRINGIFY_IMPL(value)

// Override the Arduino SDK's weak descriptor so OTA sees the reader's release version.
extern "C" const esp_app_desc_t esp_app_desc __attribute__((section(".rodata_desc"), used)) = {
    .magic_word = ESP_APP_DESC_MAGIC_WORD,
#ifdef CONFIG_BOOTLOADER_APP_SECURE_VERSION
    .secure_version = CONFIG_BOOTLOADER_APP_SECURE_VERSION,
#else
    .secure_version = 0,
#endif
    .version = CROSSPOINT_VERSION,
    .project_name = "CrossPoint",
    .time = __TIME__,
    .date = __DATE__,
    .idf_ver = "v" ANTMAN_STRINGIFY(ESP_IDF_VERSION_MAJOR) "." ANTMAN_STRINGIFY(ESP_IDF_VERSION_MINOR)
               "." ANTMAN_STRINGIFY(ESP_IDF_VERSION_PATCH),
    .min_efuse_blk_rev_full = CONFIG_ESP_EFUSE_BLOCK_REV_MIN_FULL,
    .max_efuse_blk_rev_full = CONFIG_ESP_EFUSE_BLOCK_REV_MAX_FULL,
    .mmu_page_size = 31 - __builtin_clz(CONFIG_MMU_PAGE_SIZE),
};
static_assert(sizeof(CROSSPOINT_VERSION) <= sizeof(esp_app_desc.version));
#endif
