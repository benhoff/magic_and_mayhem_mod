#pragma once
#include "order_lines_channel.hpp"
#include <QWidget>
#include <QTimer>
#include <functional>
class GlViewport;
class OrderLinesOverlay final:public QWidget {
public:
 explicit OrderLinesOverlay(GlViewport& viewport);
 std::function<std::optional<OrderLines>()> state;
 void refresh();
protected:
 void paintEvent(QPaintEvent*) override;
 bool eventFilter(QObject*,QEvent*) override;
private:
 GlViewport& viewport_;QTimer timer_;std::optional<OrderLines> current_;
 std::uint32_t suppressedSequence_=0;
};
