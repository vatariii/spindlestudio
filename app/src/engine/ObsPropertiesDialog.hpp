// SPDX-License-Identifier: GPL-2.0-or-later
//
// Source and encoder property editors reuse the upstream OBS Studio
// properties view (shared/properties-view, GPL-2.0-or-later) so every source
// and encoder option a module exposes is editable without a custom UI.
#pragma once

#include "engine/BroadcastEngine.hpp"

#include <obs.h>

class QWidget;

namespace spindle::engine {

// Window-modal dialog editing the live source settings. Changes apply
// immediately (like OBS Studio); Cancel restores the settings captured when
// the dialog opened.
void openSourceProperties(QWidget *parent, obs_source_t *source, std::function<void()> onClosed = {});

// Editor for an encoder type. settingsJson holds explicit overrides only;
// settingsJson() of the editor returns explicit overrides only (defaults are
// never written, so engine/encoder defaults are not silently frozen).
SettingsEditor *createEncoderSettingsEditor(QWidget *parent, const QString &encoderId, const QString &settingsJson);

} // namespace spindle::engine
