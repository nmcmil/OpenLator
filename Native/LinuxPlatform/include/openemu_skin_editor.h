// SPDX-License-Identifier: BSD-3-Clause
#ifndef OPENEMU_SKIN_EDITOR_H
#define OPENEMU_SKIN_EDITOR_H
#include "openemu_skin_view.h"

/* The skin editor page: a live preview of the skin being edited (drag parts,
 * 2 pt grid, alignment guides) and an inspector: the selected part's fields and
 * material, the skin's materials and print colour, and the house style that
 * restyles every skin. Wide windows put the inspector beside the preview; phone
 * widths put it in a bottom drawer under the preview. Every change is a command
 * to the owner, which writes only the user's patches and answers with
 * oe_skin_editor_update. */
typedef void (*OESkinEditorCommand)(void *context, uint32_t command, const char *target, const char *key,
                                    const char *text, double x, double y);
GtkWidget *oe_skin_editor_new(OESkinEditorCommand command, void *context);
void oe_skin_editor_update(GtkWidget *editor, const OELinuxUISkinEditor *state);
OESkinView *oe_skin_editor_get_view(GtkWidget *editor);
void oe_skin_editor_set_narrow(GtkWidget *editor, gboolean narrow);
#endif
