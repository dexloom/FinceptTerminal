// src/services/defi/DefiSettings.cpp
#include "services/defi/DefiSettings.h"

#include "storage/repositories/SettingsRepository.h"
#include "storage/secure/SecureStorage.h"

namespace fincept::services::defi {

namespace {
QString defi_url_key() {
    return QStringLiteral("defi/server_url");
}
QString defi_token_key() {
    return QStringLiteral("defi_server_token");
}
} // namespace

QString stored_server_url() {
    const auto r = SettingsRepository::instance().get(defi_url_key(), default_server_url());
    return r.is_ok() ? r.value() : default_server_url();
}

bool has_stored_token() {
    return SecureStorage::instance().read(defi_token_key()).found();
}

DefiServerConfig load_server_config() {
    DefiServerConfig config;
    const auto url = SettingsRepository::instance().get(defi_url_key(), default_server_url());
    if (url.is_err()) {
        // The stored URL is unknown: asking the default server instead could send
        // the token and the query to the wrong place.
        config.token_error = QStringLiteral("The DeFi server setting could not be read.");
        return config;
    }
    config.base_url = url.value();
    const SecretRead token = SecureStorage::instance().read(defi_token_key());
    if (token.found())
        config.token = token.value;
    else if (!token.is_not_found())
        config.token_error = QStringLiteral("The stored DeFi server token could not be read.");
    return config;
}

QString save_server_config(const QString& url, const QString& token, bool remove_token) {
    if (remove_token) {
        const auto removed = SecureStorage::instance().remove(defi_token_key());
        if (removed.is_err())
            return QString::fromStdString(removed.error());
    } else if (!token.isEmpty()) {
        const auto stored = SecureStorage::instance().store_verified(defi_token_key(), token);
        if (stored.is_err())
            return QString::fromStdString(stored.error());
    }
    const auto saved = SettingsRepository::instance().set(defi_url_key(), url, QStringLiteral("defi"));
    return saved.is_ok() ? QString() : QString::fromStdString(saved.error());
}

} // namespace fincept::services::defi
