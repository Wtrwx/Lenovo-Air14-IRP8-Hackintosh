#ifndef AIR14_NATIVE_VP9_TRANSLATE_H
#define AIR14_NATIVE_VP9_TRANSLATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    AIR14_VP9_COMMAND_WORDS = 0x1000 / sizeof(uint32_t),
    AIR14_VP9_SIDEBAND_BYTES = 0x20000,
    AIR14_VP9_ACTIVE_SIDEBAND_WORDS = 0x1038 / sizeof(uint32_t),
    AIR14_VP9_CAPTURE_BATCH_BYTES = 0x3008,
};

typedef struct {
    uint32_t commands[AIR14_VP9_COMMAND_WORDS];
    uint32_t sideband[AIR14_VP9_ACTIVE_SIDEBAND_WORDS];
    size_t commandWords;
    size_t resourceFixups;
} Air14TranslatedVP9Frame;

// Snapshot lengths and the two native buffers belong to the same frame.
bool air14StageVP9Frame(const uint32_t *commands, const uint32_t *activeSideband,
                       Air14TranslatedVP9Frame *frame);

#ifdef __cplusplus
}
#endif

#endif
