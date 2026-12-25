#pragma once
// A SecureStorage backend for the plugin tests: one JSON file stands for the
// encrypted table, so a child process sees the same values. `failing` makes
// every read an error. Include once per test binary: it also supplies the
// facade's default backend.

#include "storage/secure/SecureStorage.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>

#include <memory>

namespace fincept {

class FileSecretStore final : public ISecretBackend {
  public:
    static inline bool failing = false;

    explicit FileSecretStore(QString path) : path_(std::move(path)) {}

    SecretRead read(const QString& key) override {
        if (failing)
            return SecretRead::failure(SecretRead::Error::Busy);
        const QJsonObject all = load();
        return all.contains(key) ? SecretRead::found_value(all.value(key).toString()) : SecretRead::not_found();
    }
    Result<void> write(const QString& key, const QString& value) override {
        QJsonObject all = load();
        all.insert(key, value);
        return save(all);
    }
    Result<void> erase(const QString& key) override {
        QJsonObject all = load();
        all.remove(key);
        return save(all);
    }
    Result<void> erase_all() override { return save({}); }

    static void use(const QString& path) {
        failing = false;
        SecureStorage::instance().set_backend_for_testing(std::make_unique<FileSecretStore>(path));
    }

  private:
    QJsonObject load() const {
        QFile f(path_);
        return f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject();
    }
    Result<void> save(const QJsonObject& all) const {
        QFile f(path_);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
            return Result<void>::err("cannot write the test store");
        f.write(QJsonDocument(all).toJson());
        return Result<void>::ok();
    }
    QString path_;
};

std::unique_ptr<ISecretBackend> make_default_secret_backend() {
    return std::make_unique<FileSecretStore>(QString());
}

} // namespace fincept
