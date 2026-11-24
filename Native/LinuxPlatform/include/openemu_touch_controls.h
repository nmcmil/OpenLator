// SPDX-License-Identifier: BSD-3-Clause
#ifndef OPENEMU_TOUCH_CONTROLS_H
#define OPENEMU_TOUCH_CONTROLS_H
#include <adwaita.h>
#include <stdint.h>
typedef struct OETouchControls OETouchControls;
typedef struct OETouchControl {const char *identifier;const char *label;} OETouchControl;
typedef void (*OETouchInput)(void *context,uint64_t generation,const char *control,int pressed);
/* App-specific game input, composed solely from public native controls. The
 * returned widget owns the controller; pointer stays borrowed for its lifetime. */
OETouchControls *oe_touch_controls_new(GtkWidget *frame,gboolean touch_mode,OETouchInput input,void *context);
GtkWidget *oe_touch_controls_widget(OETouchControls *controls);
void oe_touch_controls_add_breakpoints(OETouchControls *controls,AdwApplicationWindow *window);
void oe_touch_controls_set_model(OETouchControls *controls,const OETouchControl *items,size_t count,uint64_t generation);
void oe_touch_controls_set_available(OETouchControls *controls,gboolean available);
void oe_touch_controls_reset(OETouchControls *controls);
#endif
