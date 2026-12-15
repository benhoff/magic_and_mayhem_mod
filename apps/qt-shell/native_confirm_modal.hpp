#pragma once
#include "native_overlay_types.hpp"
#include <QImage>
#include <QWidget>
#include <cstdint>

class QPushButton;

// Pure Qt overlay confirmation dialog for Chaos.exe ConfirmDialog modals
// (Quit Game, Quit Battle, Save Overwrite, Load/Delete). Consumes read-only
// HudConfirmModalSnapshot values and emits semantic button answers (0 or 1).
class NativeConfirmModal final : public QWidget {
    Q_OBJECT
public:
    explicit NativeConfirmModal(QWidget* parent = nullptr);
    bool loadAssets(const QString& installationRoot, QString* error = nullptr);
    void applyModal(const HudConfirmModalSnapshot& modal);
    void clearModal();
    bool modalActive() const { return active_; }
    std::uint32_t modalSequence() const { return active_ ? current_.sequence : 0u; }

Q_SIGNALS:
    void answerRequested(std::uint32_t answer, std::uint32_t sequence);

protected:
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
    bool eventFilter(QObject*, QEvent*) override;

private:
    QRect panelRect() const;
    void arrange();
    void submitAnswer(std::uint32_t answer);

    QImage background_;
    HudConfirmModalSnapshot current_;
    bool active_ = false;
    std::uint32_t answeredSequence_ = 0;
    QPushButton* button0_ = nullptr;
    QPushButton* button1_ = nullptr;
};
