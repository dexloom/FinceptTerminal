// src/screens/defi/DefiScreen.cpp
#include "screens/defi/DefiScreen.h"

#include "core/session/ScreenStateManager.h"
#include "screens/defi/DefiLendingTab.h"
#include "screens/defi/DefiPoolsTab.h"
#include "screens/defi/DefiServerDialog.h"
#include "screens/defi/DefiWalletTab.h"
#include "services/defi/DefiSettings.h"
#include "ui/theme/Theme.h"

#include <QEvent>
#include <QHBoxLayout>
#include <QVBoxLayout>

#include <algorithm>

namespace fincept::screens {

using namespace fincept::services::defi;

namespace {
QString defi_chain_name(int id) {
    switch (id) {
        case 1:
            return DefiScreen::tr("Ethereum");
        case 56:
            return DefiScreen::tr("BNB Smart Chain");
        case 8453:
            return DefiScreen::tr("Base");
        case 42161:
            return DefiScreen::tr("Arbitrum");
        default:
            return DefiScreen::tr("Chain %1").arg(id);
    }
}

/// Built from theme tokens, so the theme manager's re-style pass keeps it current.
QString defi_style() {
    namespace c = ui::colors;
    const QString small = ui::fonts::px(-2);
    const QString big = ui::fonts::px(2);
    QString s;
    s += QStringLiteral("#defiScreen, #defiPanel { background:%1; color:%2; }").arg(c::BG_BASE(), c::TEXT_PRIMARY());
    s += QStringLiteral("#defiHeader { background:%1; border-bottom:1px solid %2; }")
             .arg(c::BG_RAISED(), c::BORDER_DIM());
    s += QStringLiteral("#defiTitle { color:%1; font-weight:700; }").arg(c::AMBER());
    s += QStringLiteral("#defiStamp { color:%1; font-size:%2px; }").arg(c::TEXT_SECONDARY(), small);
    s += QStringLiteral("#defiText { color:%1; }").arg(c::TEXT_PRIMARY());
    s += QStringLiteral("#defiHeading { color:%1; font-weight:700; }").arg(c::TEXT_PRIMARY());
    s += QStringLiteral("#defiSection { color:%1; font-weight:700; padding-top:6px; }").arg(c::AMBER());
    s += QStringLiteral("#defiWarn { color:%1; }").arg(c::WARNING());
    s += QStringLiteral("#defiError { color:%1; }").arg(c::DANGER());
    s += QStringLiteral("#defiTile { background:%1; border:1px solid %2; }").arg(c::BG_SURFACE(), c::BORDER_DIM());
    s += QStringLiteral("#defiTileValue { color:%1; font-size:%2px; font-weight:700; }").arg(c::TEXT_PRIMARY(), big);
    s += QStringLiteral("#defiTileWarn { color:%1; font-size:%2px; font-weight:700; }").arg(c::WARNING(), big);
    s += QStringLiteral("#defiTileDanger { color:%1; font-size:%2px; font-weight:700; }").arg(c::DANGER(), big);
    s += QStringLiteral("#defiScreen QLineEdit, #defiScreen QComboBox { background:%1; color:%2; "
                        "border:1px solid %3; padding:4px 6px; }")
             .arg(c::BG_SURFACE(), c::TEXT_PRIMARY(), c::BORDER_MED());
    s += QStringLiteral("#defiScreen QPushButton { background:%1; color:%2; border:1px solid %3; padding:4px 12px; }"
                        "#defiScreen QPushButton:hover { background:%4; }")
             .arg(c::BG_SURFACE(), c::TEXT_PRIMARY(), c::BORDER_MED(), c::BG_HOVER());
    s += QStringLiteral("#defiScreen QPushButton:checked, #defiScreen QPushButton#defiPrimary "
                        "{ background:%1; color:%2; border-color:%1; }")
             .arg(c::AMBER(), c::TEXT_ON_ACCENT());
    s += QStringLiteral("#defiScreen QTableWidget { background:%1; alternate-background-color:%2; color:%3; "
                        "border:1px solid %4; selection-background-color:%5; selection-color:%3; }")
             .arg(c::BG_SURFACE(), c::ROW_ALT(), c::TEXT_PRIMARY(), c::BORDER_DIM(), c::BG_HOVER());
    s += QStringLiteral("#defiScreen QHeaderView::section { background:%1; color:%2; border:none; "
                        "border-bottom:1px solid %3; padding:4px 8px; font-weight:700; }")
             .arg(c::BG_RAISED(), c::TEXT_SECONDARY(), c::BORDER_DIM());
    s += QStringLiteral("#defiScreen QTabBar::tab { background:%1; color:%2; padding:6px 18px; border:none; "
                        "border-bottom:2px solid transparent; }"
                        "#defiScreen QTabBar::tab:selected { color:%3; border-bottom-color:%4; }"
                        "#defiScreen QTabWidget::pane { border:none; }")
             .arg(c::BG_BASE(), c::TEXT_SECONDARY(), c::TEXT_PRIMARY(), c::AMBER());
    return s;
}
} // namespace

DefiScreen::DefiScreen(QWidget* parent) : DefiScreen(&load_server_config, parent) {
    server_editable_ = true;
}

DefiScreen::DefiScreen(DefiService::ConfigProvider config, QWidget* parent)
    : QWidget(parent), config_(std::move(config)) {
    setObjectName(QStringLiteral("defiScreen"));
    setAttribute(Qt::WA_StyledBackground);
    setStyleSheet(defi_style());
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    service_ = new DefiService(config_, this);
    build_ui();
}

DefiContext DefiScreen::context() {
    DefiContext c;
    c.config = config_;
    c.chain = chain_ && chain_->currentData().isValid() ? chain_->currentData().toInt() : 1;
    c.protocols = chain_ ? protocols_.value(c.chain) : QStringList();
    c.open_server_settings = [this]() { edit_server(); };
    c.open_wallet = [this](const QString& address) {
        show_tab(tabs_->indexOf(wallet_));
        wallet_->show_wallet(address);
    };
    return c;
}

void DefiScreen::build_ui() {
    content_ = new QWidget(this);
    layout()->addWidget(content_);
    auto* v = new QVBoxLayout(content_);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);

    auto* header = new QWidget(content_);
    header->setObjectName(QStringLiteral("defiHeader"));
    header->setAttribute(Qt::WA_StyledBackground);
    auto* h = new QHBoxLayout(header);
    h->setContentsMargins(12, 6, 12, 6);
    h->addWidget(defi_label(tr("DEFI"), "defiTitle", header));
    h->addSpacing(8);
    h->addWidget(defi_label(tr("read-only"), "defiStamp", header));
    h->addStretch();
    chain_status_ = defi_label({}, "defiWarn", header);
    h->addWidget(chain_status_);
    h->addWidget(defi_label(tr("Chain"), "defiStamp", header));
    chain_ = new QComboBox(header);
    chain_->addItem(tr("Ethereum"), 1);
    chain_->setAccessibleName(tr("Chain"));
    chain_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    h->addWidget(chain_);
    h->addSpacing(12);
    server_url_ = defi_label(config_().base_url, "defiStamp", header);
    h->addWidget(server_url_);
    auto* server = new QPushButton(tr("SERVER…"), header);
    connect(server, &QPushButton::clicked, this, &DefiScreen::edit_server);
    h->addWidget(server);
    v->addWidget(header);

    tabs_ = new QTabWidget(content_);
    tabs_->setDocumentMode(true);
    const DefiContext c = context();
    pools_ = new DefiPoolsTab(c, tabs_);
    lending_ = new DefiLendingTab(c, tabs_);
    wallet_ = new DefiWalletTab(c, tabs_);
    tabs_->addTab(pools_, tr("Pools"));
    tabs_->addTab(lending_, tr("Lending"));
    tabs_->addTab(wallet_, tr("Wallet"));
    v->addWidget(tabs_, 1);

    connect(chain_, &QComboBox::activated, this, &DefiScreen::on_chain_changed);
    connect(tabs_, &QTabWidget::currentChanged, this, [this]() {
        activate_current();
        ScreenStateManager::instance().notify_changed(this);
    });
}

void DefiScreen::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    if (!chains_requested_)
        load_chains();
    activate_current();
}

void DefiScreen::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange && content_) {
        // Rebuilt in the new language; what was loaded is asked for again on use.
        const int tab = tabs_->currentIndex();
        service_->cancel(DefiService::Slot::Chains);
        delete content_;
        chain_ = nullptr;
        build_ui();
        tabs_->setCurrentIndex(tab);
        chains_requested_ = false;
        if (isVisible()) {
            load_chains();
            activate_current();
        }
    }
    QWidget::changeEvent(event);
}

void DefiScreen::load_chains() {
    chains_requested_ = true;
    chain_status_->clear();
    service_->fetch_chains([this](const DefiReply<QVector<Chain>>& r) {
        if (!r.ok) {
            chain_status_->setText(r.error.unreachable ? tr("server not reachable") : defi_error_text(r.error));
            chains_requested_ = false; // ask again the next time the screen is opened
            return;
        }
        const int selected = chain_->currentData().toInt();
        const QSignalBlocker block(chain_);
        chain_->clear();
        protocols_.clear();
        for (const Chain& chain : r.data) {
            chain_->addItem(defi_chain_name(chain.id), chain.id);
            protocols_.insert(chain.id, chain.protocols);
        }
        const int index = chain_->findData(selected);
        chain_->setCurrentIndex(index < 0 ? 0 : index);
        if (chain_->currentData().toInt() != selected)
            on_chain_changed();
        else
            apply_protocols();
    });
}

void DefiScreen::on_chain_changed() {
    reset_tabs();
    activate_current();
}

void DefiScreen::reset_tabs() {
    const int chain = context().chain;
    pools_->reset(chain);
    lending_->reset(chain);
    wallet_->reset(chain);
    apply_protocols();
}

void DefiScreen::apply_protocols() {
    const QStringList protocols = context().protocols;
    // The lending pages first: switching to that tab reads its current page.
    lending_->set_protocols(protocols);
    tabs_->setTabVisible(tabs_->indexOf(pools_),
                         defi_offers(protocols, "uniswap") || defi_offers(protocols, "curve"));
    tabs_->setTabVisible(tabs_->indexOf(lending_),
                         defi_offers(protocols, "aave-v3") || defi_offers(protocols, "morpho"));
}

void DefiScreen::activate_current() {
    // Only Lending has something to show without being asked for it.
    if (isVisible() && tabs_->currentWidget() == lending_)
        lending_->activate();
}

void DefiScreen::show_tab(int index) {
    tabs_->setCurrentIndex(index);
}

void DefiScreen::edit_server() {
    if (!server_editable_)
        return;
    DefiServerDialog dialog(this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    server_url_->setText(config_().base_url);
    // Another server: nothing shown or in flight belongs to it.
    reset_tabs();
    load_chains();
    activate_current();
}

void DefiScreen::restore_state(const QVariantMap& state) {
    const QString a = state.value("token_a").toString();
    const QString b = state.value("token_b").toString();
    if (!a.isEmpty() && !b.isEmpty())
        pools_->set_token_texts(a, b);
    const QString range = state.value("range").toString();
    if (!range.isEmpty())
        pools_->set_range(range);
    tabs_->setCurrentIndex(std::clamp(state.value("tab").toInt(), 0, tabs_->count() - 1));
}

QVariantMap DefiScreen::save_state() const {
    // Choices only; no wallet address is written down.
    return {{"tab", tabs_->currentIndex()},
            {"token_a", pools_->token_a_text()},
            {"token_b", pools_->token_b_text()},
            {"range", pools_->range()}};
}

} // namespace fincept::screens
