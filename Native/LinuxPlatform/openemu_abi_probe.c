// SPDX-License-Identifier: BSD-3-Clause
// Generated ABI probes for the app-owned C facade.
#include <stddef.h>
#include "openlator_ui.h"
#include "openemu_pipewire_output.h"
#include "openemu_sdl_gamepads.h"
#include "openlator_platform.h"
#include "openemu_http.h"
_Static_assert(sizeof(OELinuxUILibrarySelectionKind) == sizeof(int32_t), "Enum ABI");
_Static_assert(sizeof(OELinuxUINavigation) == sizeof(int32_t), "Enum ABI");
_Static_assert(sizeof(OELinuxUIImportOrigin) == sizeof(int32_t), "Enum ABI");
_Static_assert(sizeof(OELinuxUIGameActionKind) == sizeof(int32_t), "Enum ABI");
_Static_assert(sizeof(OELinuxUIInputDeviceKind) == sizeof(int32_t), "Enum ABI");
_Static_assert(sizeof(OELinuxUIPreferenceKind) == sizeof(int32_t), "Enum ABI");
_Static_assert(sizeof(oe_pipewire_output_state) == sizeof(int32_t), "Enum ABI");
_Static_assert(sizeof(oe_sdl_gamepad_button) == sizeof(int32_t), "Enum ABI");
_Static_assert(sizeof(oe_sdl_gamepad_axis) == sizeof(int32_t), "Enum ABI");
_Static_assert(sizeof(oe_sdl_gamepad_device_event) == sizeof(int32_t), "Enum ABI");
_Static_assert(sizeof(oe_sdl_gamepad_mapping_source) == sizeof(int32_t), "Enum ABI");
_Static_assert(sizeof(oe_sdl_gamepad_capability) == sizeof(int32_t), "Enum ABI");
size_t oe_abi_size_OELinuxUISidebarItem(void) { return sizeof(OELinuxUISidebarItem); }
size_t oe_abi_offset_OELinuxUISidebarItem_identifier(void) { return offsetof(OELinuxUISidebarItem,identifier); }
size_t oe_abi_offset_OELinuxUISidebarItem_name(void) { return offsetof(OELinuxUISidebarItem,name); }
size_t oe_abi_offset_OELinuxUISidebarItem_icon_name(void) { return offsetof(OELinuxUISidebarItem,icon_name); }
size_t oe_abi_offset_OELinuxUISidebarItem_game_count(void) { return offsetof(OELinuxUISidebarItem,game_count); }
size_t oe_abi_size_OELinuxUIGame(void) { return sizeof(OELinuxUIGame); }
size_t oe_abi_offset_OELinuxUIGame_identifier(void) { return offsetof(OELinuxUIGame,identifier); }
size_t oe_abi_offset_OELinuxUIGame_title(void) { return offsetof(OELinuxUIGame,title); }
size_t oe_abi_offset_OELinuxUIGame_system_name(void) { return offsetof(OELinuxUIGame,system_name); }
size_t oe_abi_offset_OELinuxUIGame_artwork_path(void) { return offsetof(OELinuxUIGame,artwork_path); }
size_t oe_abi_offset_OELinuxUIGame_rating(void) { return offsetof(OELinuxUIGame,rating); }
size_t oe_abi_offset_OELinuxUIGame_favorite(void) { return offsetof(OELinuxUIGame,favorite); }
size_t oe_abi_offset_OELinuxUIGame_last_played(void) { return offsetof(OELinuxUIGame,last_played); }
size_t oe_abi_offset_OELinuxUIGame_last_played_timestamp(void) { return offsetof(OELinuxUIGame,last_played_timestamp); }
size_t oe_abi_size_OELinuxUISaveState(void) { return sizeof(OELinuxUISaveState); }
size_t oe_abi_offset_OELinuxUISaveState_identifier(void) { return offsetof(OELinuxUISaveState,identifier); }
size_t oe_abi_offset_OELinuxUISaveState_name(void) { return offsetof(OELinuxUISaveState,name); }
size_t oe_abi_offset_OELinuxUISaveState_timestamp(void) { return offsetof(OELinuxUISaveState,timestamp); }
size_t oe_abi_size_OELinuxUISavedSession(void) { return sizeof(OELinuxUISavedSession); }
size_t oe_abi_offset_OELinuxUISavedSession_identifier(void) { return offsetof(OELinuxUISavedSession,identifier); }
size_t oe_abi_offset_OELinuxUISavedSession_title(void) { return offsetof(OELinuxUISavedSession,title); }
size_t oe_abi_offset_OELinuxUISavedSession_description(void) { return offsetof(OELinuxUISavedSession,description); }
size_t oe_abi_offset_OELinuxUISavedSession_preview_path(void) { return offsetof(OELinuxUISavedSession,preview_path); }
size_t oe_abi_size_OELinuxUIScreenshot(void) { return sizeof(OELinuxUIScreenshot); }
size_t oe_abi_offset_OELinuxUIScreenshot_identifier(void) { return offsetof(OELinuxUIScreenshot,identifier); }
size_t oe_abi_offset_OELinuxUIScreenshot_path(void) { return offsetof(OELinuxUIScreenshot,path); }
size_t oe_abi_offset_OELinuxUIScreenshot_title(void) { return offsetof(OELinuxUIScreenshot,title); }
size_t oe_abi_offset_OELinuxUIScreenshot_description(void) { return offsetof(OELinuxUIScreenshot,description); }
size_t oe_abi_size_OELinuxUICore(void) { return sizeof(OELinuxUICore); }
size_t oe_abi_offset_OELinuxUICore_identifier(void) { return offsetof(OELinuxUICore,identifier); }
size_t oe_abi_offset_OELinuxUICore_name(void) { return offsetof(OELinuxUICore,name); }
size_t oe_abi_offset_OELinuxUICore_version(void) { return offsetof(OELinuxUICore,version); }
size_t oe_abi_offset_OELinuxUICore_systems(void) { return offsetof(OELinuxUICore,systems); }
size_t oe_abi_size_OELinuxUISystemFile(void) { return sizeof(OELinuxUISystemFile); }
size_t oe_abi_offset_OELinuxUISystemFile_identifier(void) { return offsetof(OELinuxUISystemFile,identifier); }
size_t oe_abi_offset_OELinuxUISystemFile_description(void) { return offsetof(OELinuxUISystemFile,description); }
size_t oe_abi_offset_OELinuxUISystemFile_system_name(void) { return offsetof(OELinuxUISystemFile,system_name); }
size_t oe_abi_offset_OELinuxUISystemFile_file_name(void) { return offsetof(OELinuxUISystemFile,file_name); }
size_t oe_abi_offset_OELinuxUISystemFile_status(void) { return offsetof(OELinuxUISystemFile,status); }
size_t oe_abi_offset_OELinuxUISystemFile_installed(void) { return offsetof(OELinuxUISystemFile,installed); }
size_t oe_abi_size_OELinuxUIControl(void) { return sizeof(OELinuxUIControl); }
size_t oe_abi_offset_OELinuxUIControl_system_identifier(void) { return offsetof(OELinuxUIControl,system_identifier); }
size_t oe_abi_offset_OELinuxUIControl_system_name(void) { return offsetof(OELinuxUIControl,system_name); }
size_t oe_abi_offset_OELinuxUIControl_control_identifier(void) { return offsetof(OELinuxUIControl,control_identifier); }
size_t oe_abi_offset_OELinuxUIControl_control_label(void) { return offsetof(OELinuxUIControl,control_label); }
size_t oe_abi_offset_OELinuxUIControl_controller_image_path(void) { return offsetof(OELinuxUIControl,controller_image_path); }
size_t oe_abi_offset_OELinuxUIControl_device_identifier(void) { return offsetof(OELinuxUIControl,device_identifier); }
size_t oe_abi_offset_OELinuxUIControl_device_kind(void) { return offsetof(OELinuxUIControl,device_kind); }
size_t oe_abi_offset_OELinuxUIControl_binding_label(void) { return offsetof(OELinuxUIControl,binding_label); }
size_t oe_abi_offset_OELinuxUIControl_default_binding_label(void) { return offsetof(OELinuxUIControl,default_binding_label); }
size_t oe_abi_offset_OELinuxUIControl_player_count(void) { return offsetof(OELinuxUIControl,player_count); }
size_t oe_abi_offset_OELinuxUIControl_player(void) { return offsetof(OELinuxUIControl,player); }
size_t oe_abi_offset_OELinuxUIControl_keyval(void) { return offsetof(OELinuxUIControl,keyval); }
size_t oe_abi_offset_OELinuxUIControl_default_keyval(void) { return offsetof(OELinuxUIControl,default_keyval); }
size_t oe_abi_offset_OELinuxUIControl_position_x(void) { return offsetof(OELinuxUIControl,position_x); }
size_t oe_abi_offset_OELinuxUIControl_position_y(void) { return offsetof(OELinuxUIControl,position_y); }
size_t oe_abi_size_OELinuxUIInputDevice(void) { return sizeof(OELinuxUIInputDevice); }
size_t oe_abi_offset_OELinuxUIInputDevice_identifier(void) { return offsetof(OELinuxUIInputDevice,identifier); }
size_t oe_abi_offset_OELinuxUIInputDevice_name(void) { return offsetof(OELinuxUIInputDevice,name); }
size_t oe_abi_offset_OELinuxUIInputDevice_kind(void) { return offsetof(OELinuxUIInputDevice,kind); }
size_t oe_abi_offset_OELinuxUIInputDevice_player(void) { return offsetof(OELinuxUIInputDevice,player); }
size_t oe_abi_offset_OELinuxUIInputDevice_detail(void) { return offsetof(OELinuxUIInputDevice,detail); }
size_t oe_abi_size_OELinuxUICallbacks(void) { return sizeof(OELinuxUICallbacks); }
size_t oe_abi_offset_OELinuxUICallbacks_context(void) { return offsetof(OELinuxUICallbacks,context); }
size_t oe_abi_offset_OELinuxUICallbacks_library_selection_changed(void) { return offsetof(OELinuxUICallbacks,library_selection_changed); }
size_t oe_abi_offset_OELinuxUICallbacks_game_selection_changed(void) { return offsetof(OELinuxUICallbacks,game_selection_changed); }
size_t oe_abi_offset_OELinuxUICallbacks_search_changed(void) { return offsetof(OELinuxUICallbacks,search_changed); }
size_t oe_abi_offset_OELinuxUICallbacks_import_requested(void) { return offsetof(OELinuxUICallbacks,import_requested); }
size_t oe_abi_offset_OELinuxUICallbacks_new_collection_requested(void) { return offsetof(OELinuxUICallbacks,new_collection_requested); }
size_t oe_abi_offset_OELinuxUICallbacks_organize_library_requested(void) { return offsetof(OELinuxUICallbacks,organize_library_requested); }
size_t oe_abi_offset_OELinuxUICallbacks_export_library_requested(void) { return offsetof(OELinuxUICallbacks,export_library_requested); }
size_t oe_abi_offset_OELinuxUICallbacks_game_activated(void) { return offsetof(OELinuxUICallbacks,game_activated); }
size_t oe_abi_offset_OELinuxUICallbacks_game_action_requested(void) { return offsetof(OELinuxUICallbacks,game_action_requested); }
size_t oe_abi_offset_OELinuxUICallbacks_game_closed(void) { return offsetof(OELinuxUICallbacks,game_closed); }
size_t oe_abi_offset_OELinuxUICallbacks_game_paused(void) { return offsetof(OELinuxUICallbacks,game_paused); }
size_t oe_abi_offset_OELinuxUICallbacks_game_reset(void) { return offsetof(OELinuxUICallbacks,game_reset); }
size_t oe_abi_offset_OELinuxUICallbacks_save_state_requested(void) { return offsetof(OELinuxUICallbacks,save_state_requested); }
size_t oe_abi_offset_OELinuxUICallbacks_screenshot_requested(void) { return offsetof(OELinuxUICallbacks,screenshot_requested); }
size_t oe_abi_offset_OELinuxUICallbacks_load_save_state_requested(void) { return offsetof(OELinuxUICallbacks,load_save_state_requested); }
size_t oe_abi_offset_OELinuxUICallbacks_preference_changed(void) { return offsetof(OELinuxUICallbacks,preference_changed); }
size_t oe_abi_offset_OELinuxUICallbacks_system_file_install_requested(void) { return offsetof(OELinuxUICallbacks,system_file_install_requested); }
size_t oe_abi_offset_OELinuxUICallbacks_control_binding_requested(void) { return offsetof(OELinuxUICallbacks,control_binding_requested); }
size_t oe_abi_offset_OELinuxUICallbacks_control_capture_requested(void) { return offsetof(OELinuxUICallbacks,control_capture_requested); }
size_t oe_abi_offset_OELinuxUICallbacks_control_reset_requested(void) { return offsetof(OELinuxUICallbacks,control_reset_requested); }
size_t oe_abi_offset_OELinuxUICallbacks_volume_changed(void) { return offsetof(OELinuxUICallbacks,volume_changed); }
size_t oe_abi_offset_OELinuxUICallbacks_input_reset(void) { return offsetof(OELinuxUICallbacks,input_reset); }
size_t oe_abi_offset_OELinuxUICallbacks_test_pattern_requested(void) { return offsetof(OELinuxUICallbacks,test_pattern_requested); }
size_t oe_abi_offset_OELinuxUICallbacks_poll(void) { return offsetof(OELinuxUICallbacks,poll); }
size_t oe_abi_offset_OELinuxUICallbacks_key_event(void) { return offsetof(OELinuxUICallbacks,key_event); }
size_t oe_abi_offset_OELinuxUICallbacks_dispatch(void) { return offsetof(OELinuxUICallbacks,dispatch); }
size_t oe_abi_offset_OELinuxUICallbacks_key_is_bound(void) { return offsetof(OELinuxUICallbacks,key_is_bound); }
size_t oe_abi_offset_OELinuxUICallbacks_sort_changed(void) { return offsetof(OELinuxUICallbacks,sort_changed); }
size_t oe_abi_offset_OELinuxUICallbacks_load_more(void) { return offsetof(OELinuxUICallbacks,load_more); }
size_t oe_abi_offset_OELinuxUICallbacks_quit_requested(void) { return offsetof(OELinuxUICallbacks,quit_requested); }
size_t oe_abi_offset_OELinuxUICallbacks_control_capture_cancelled(void) { return offsetof(OELinuxUICallbacks,control_capture_cancelled); }
size_t oe_abi_offset_OELinuxUICallbacks_touch_input(void) { return offsetof(OELinuxUICallbacks,touch_input); }
size_t oe_abi_offset_OELinuxUICallbacks_load_more_saves(void) { return offsetof(OELinuxUICallbacks,load_more_saves); }
size_t oe_abi_offset_OELinuxUICallbacks_load_more_screenshots(void) { return offsetof(OELinuxUICallbacks,load_more_screenshots); }
size_t oe_abi_offset_OELinuxUICallbacks_control_player_requested(void) { return offsetof(OELinuxUICallbacks,control_player_requested); }
size_t oe_abi_size_oe_pipewire_output_config(void) { return sizeof(oe_pipewire_output_config); }
size_t oe_abi_offset_oe_pipewire_output_config_sample_rate(void) { return offsetof(oe_pipewire_output_config,sample_rate); }
size_t oe_abi_offset_oe_pipewire_output_config_channels(void) { return offsetof(oe_pipewire_output_config,channels); }
size_t oe_abi_offset_oe_pipewire_output_config_ring_capacity_frames(void) { return offsetof(oe_pipewire_output_config,ring_capacity_frames); }
size_t oe_abi_offset_oe_pipewire_output_config_stream_name(void) { return offsetof(oe_pipewire_output_config,stream_name); }
size_t oe_abi_size_oe_pipewire_output_stats(void) { return sizeof(oe_pipewire_output_stats); }
size_t oe_abi_offset_oe_pipewire_output_stats_queued_frames(void) { return offsetof(oe_pipewire_output_stats,queued_frames); }
size_t oe_abi_offset_oe_pipewire_output_stats_underrun_count(void) { return offsetof(oe_pipewire_output_stats,underrun_count); }
size_t oe_abi_offset_oe_pipewire_output_stats_underrun_frames(void) { return offsetof(oe_pipewire_output_stats,underrun_frames); }
size_t oe_abi_size_oe_sdl_gamepad_device_info(void) { return sizeof(oe_sdl_gamepad_device_info); }
size_t oe_abi_offset_oe_sdl_gamepad_device_info_instance_id(void) { return offsetof(oe_sdl_gamepad_device_info,instance_id); }
size_t oe_abi_offset_oe_sdl_gamepad_device_info_player_index(void) { return offsetof(oe_sdl_gamepad_device_info,player_index); }
size_t oe_abi_offset_oe_sdl_gamepad_device_info_vendor_id(void) { return offsetof(oe_sdl_gamepad_device_info,vendor_id); }
size_t oe_abi_offset_oe_sdl_gamepad_device_info_product_id(void) { return offsetof(oe_sdl_gamepad_device_info,product_id); }
size_t oe_abi_offset_oe_sdl_gamepad_device_info_product_version(void) { return offsetof(oe_sdl_gamepad_device_info,product_version); }
size_t oe_abi_offset_oe_sdl_gamepad_device_info_name(void) { return offsetof(oe_sdl_gamepad_device_info,name); }
size_t oe_abi_offset_oe_sdl_gamepad_device_info_mapping_source(void) { return offsetof(oe_sdl_gamepad_device_info,mapping_source); }
size_t oe_abi_offset_oe_sdl_gamepad_device_info_capabilities(void) { return offsetof(oe_sdl_gamepad_device_info,capabilities); }
size_t oe_abi_offset_oe_sdl_gamepad_device_info_guid(void) { return offsetof(oe_sdl_gamepad_device_info,guid); }
size_t oe_abi_size_oe_sdl_gamepad_callbacks(void) { return sizeof(oe_sdl_gamepad_callbacks); }
size_t oe_abi_offset_oe_sdl_gamepad_callbacks_device(void) { return offsetof(oe_sdl_gamepad_callbacks,device); }
size_t oe_abi_offset_oe_sdl_gamepad_callbacks_button(void) { return offsetof(oe_sdl_gamepad_callbacks,button); }
size_t oe_abi_offset_oe_sdl_gamepad_callbacks_axis(void) { return offsetof(oe_sdl_gamepad_callbacks,axis); }
