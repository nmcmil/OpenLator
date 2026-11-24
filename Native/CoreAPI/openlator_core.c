// Copyright (c) 2026 OpenLator contributors
// SPDX-License-Identifier: BSD-3-Clause

#include "openlator_core.h"

#include <stddef.h>
#include <stdio.h>

static OECoreResult invalid_api(char *error, size_t error_size, const char *operation) {
    if (error != NULL && error_size > 0) {
        snprintf(error, error_size, "Core API does not implement %s", operation);
    }
    return OE_CORE_ERROR_INCOMPATIBLE_ABI;
}

OECoreResult oe_core_api_validate(const OECoreAPI *api, char *error, size_t error_size) {
    if (api == NULL) return invalid_api(error, error_size, "an API table");
    if (api->abi_version != OE_LINUX_CORE_ABI_VERSION) {
        if (error != NULL && error_size > 0) {
            snprintf(error, error_size, "Core ABI %u is incompatible with host ABI %u", api->abi_version, OE_LINUX_CORE_ABI_VERSION);
        }
        return OE_CORE_ERROR_INCOMPATIBLE_ABI;
    }
    if (api->struct_size < OE_CORE_API_V1_SIZE) return invalid_api(error, error_size, "the complete v1 table");
    if (api->identifier == NULL || api->display_name == NULL || api->create == NULL || api->destroy == NULL) {
        return invalid_api(error, error_size, "identity and lifecycle operations");
    }
    return OE_CORE_OK;
}

#define OE_REQUIRE_API(api, member, error, error_size) \
    do { if ((api) == NULL || (api)->member == NULL) return invalid_api((error), (error_size), #member); } while (0)

OECoreResult oe_core_api_create(const OECoreAPI *api, const OECoreHostCallbacks *callbacks, OECoreHandle **out_core, char *error, size_t error_size) {
    OECoreResult result = oe_core_api_validate(api, error, error_size);
    if (result != OE_CORE_OK) return result;
    return api->create(callbacks, out_core, error, error_size);
}

void oe_core_api_destroy(const OECoreAPI *api, OECoreHandle *core) {
    if (api != NULL && api->destroy != NULL && core != NULL) api->destroy(core);
}

OECoreResult oe_core_api_load_rom(const OECoreAPI *api, OECoreHandle *core, const char *path, char *error, size_t error_size) {
    OE_REQUIRE_API(api, load_rom, error, error_size); return api->load_rom(core, path, error, error_size);
}
OECoreResult oe_core_api_start(const OECoreAPI *api, OECoreHandle *core, char *error, size_t error_size) {
    OE_REQUIRE_API(api, start, error, error_size); return api->start(core, error, error_size);
}
OECoreResult oe_core_api_stop(const OECoreAPI *api, OECoreHandle *core, char *error, size_t error_size) {
    OE_REQUIRE_API(api, stop, error, error_size); return api->stop(core, error, error_size);
}
OECoreResult oe_core_api_reset(const OECoreAPI *api, OECoreHandle *core, char *error, size_t error_size) {
    OE_REQUIRE_API(api, reset, error, error_size); return api->reset(core, error, error_size);
}
OECoreResult oe_core_api_execute_frame(const OECoreAPI *api, OECoreHandle *core, char *error, size_t error_size) {
    OE_REQUIRE_API(api, execute_frame, error, error_size); return api->execute_frame(core, error, error_size);
}
OECoreResult oe_core_api_set_paused(const OECoreAPI *api, OECoreHandle *core, uint8_t paused, char *error, size_t error_size) {
    OE_REQUIRE_API(api, set_paused, error, error_size); return api->set_paused(core, paused, error, error_size);
}
OECoreResult oe_core_api_set_rate(const OECoreAPI *api, OECoreHandle *core, double rate, char *error, size_t error_size) {
    OE_REQUIRE_API(api, set_rate, error, error_size); return api->set_rate(core, rate, error, error_size);
}
double oe_core_api_frame_rate(const OECoreAPI *api, const OECoreHandle *core) {
    return api != NULL && api->frame_rate != NULL ? api->frame_rate(core) : 0.0;
}
OECoreResult oe_core_api_video_descriptor(const OECoreAPI *api, const OECoreHandle *core, OEVideoDescriptor *descriptor, char *error, size_t error_size) {
    OE_REQUIRE_API(api, video_descriptor, error, error_size); return api->video_descriptor(core, descriptor, error, error_size);
}
OECoreResult oe_core_api_audio_descriptor(const OECoreAPI *api, const OECoreHandle *core, OEAudioDescriptor *descriptor, char *error, size_t error_size) {
    OE_REQUIRE_API(api, audio_descriptor, error, error_size); return api->audio_descriptor(core, descriptor, error, error_size);
}
OECoreResult oe_core_api_set_input(const OECoreAPI *api, OECoreHandle *core, uint32_t player, const char *logical_control, float value, char *error, size_t error_size) {
    OE_REQUIRE_API(api, set_input, error, error_size); return api->set_input(core, player, logical_control, value, error, error_size);
}
OECoreResult oe_core_api_serialize_state(const OECoreAPI *api, OECoreHandle *core, void *buffer, size_t *in_out_size, char *error, size_t error_size) {
    OE_REQUIRE_API(api, serialize_state, error, error_size); return api->serialize_state(core, buffer, in_out_size, error, error_size);
}
OECoreResult oe_core_api_deserialize_state(const OECoreAPI *api, OECoreHandle *core, const void *buffer, size_t size, char *error, size_t error_size) {
    OE_REQUIRE_API(api, deserialize_state, error, error_size); return api->deserialize_state(core, buffer, size, error, error_size);
}

/* A member past the v1 table exists only when the core's table is long enough. */
#define OE_HAS_MEMBER(api, member) \
    ((api) != NULL && (api)->struct_size >= offsetof(OECoreAPI, member) + sizeof((api)->member) && (api)->member != NULL)

OECoreResult oe_core_api_read_hardware_save(const OECoreAPI *api, OECoreHandle *core, void *buffer, size_t *in_out_size, char *error, size_t error_size) {
    if (!OE_HAS_MEMBER(api, read_hardware_save)) {
        if (error != NULL && error_size > 0) snprintf(error, error_size, "This core does not expose its hardware save");
        return OE_CORE_ERROR_UNSUPPORTED;
    }
    return api->read_hardware_save(core, buffer, in_out_size, error, error_size);
}
OECoreResult oe_core_api_write_hardware_save(const OECoreAPI *api, OECoreHandle *core, const void *buffer, size_t size, char *error, size_t error_size) {
    if (!OE_HAS_MEMBER(api, write_hardware_save)) {
        if (error != NULL && error_size > 0) snprintf(error, error_size, "This core does not expose its hardware save");
        return OE_CORE_ERROR_UNSUPPORTED;
    }
    return api->write_hardware_save(core, buffer, size, error, error_size);
}
