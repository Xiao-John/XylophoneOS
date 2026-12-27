// SPDX-License-Identifier: LicenseRef-MITNC-1.0
#pragma once
class Background;
namespace mobius {
namespace session { class client; }
void attach_session(Background& desktop, session::client& runtime);
}
