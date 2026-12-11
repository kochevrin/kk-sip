#pragma once

#include <QString>

// Tells the administrator's update script (docs/provisioning.md, "Updates") that this user
// is on a call, so it does not close kk-sip to upgrade it. While any call exists kk-sip keeps
// a file named after the user in %ProgramData%\kk-sip\busy; only when that folder exists,
// which the update script creates. KKSIP_BUSY_DIR overrides the folder (tests).
namespace BusyMarker {

QString path(); // empty when there is no marker folder
void set(bool busy);

} // namespace BusyMarker
