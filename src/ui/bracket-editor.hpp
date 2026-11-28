/*
HyperDrive Companion
Copyright (C) 2026 Voidscape Development

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program. If not, see <https://www.gnu.org/licenses/>
*/
#pragma once

/*
 * The Bracket Focus editor: every setting of a Bracket Focus source, a page
 * per group of its properties, with a live preview. Changes reach the source
 * right away; Revert puts back what it had when the editor opened.
 */

#include <obs.h>

namespace bracket_editor {

/**
 * Opens the one editor on a source (null: the one it shows, or the first).
 * From its properties, closes them with OK first: their Cancel would undo the editor's changes.
 */
void show(obs_source_t *source = nullptr, bool fromProperties = false);
/** Before OBS goes away */
void close();

} // namespace bracket_editor
