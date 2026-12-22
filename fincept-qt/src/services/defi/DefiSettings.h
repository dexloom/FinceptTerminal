// src/services/defi/DefiSettings.h
//
// Where the DeFi data server is: the URL in the settings table, the optional
// bearer token in SecureStorage.
#pragma once
#include "services/defi/DefiService.h"

namespace fincept::services::defi {

/// The stored configuration (defaults applied). A token that cannot be READ is an
/// error in `token_error`, never "no token".
DefiServerConfig load_server_config();
QString stored_server_url();
bool has_stored_token();

/// `token` empty keeps the stored one; `remove_token` erases it. Empty on success.
QString save_server_config(const QString& url, const QString& token, bool remove_token);

} // namespace fincept::services::defi
