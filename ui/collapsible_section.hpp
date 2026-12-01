#pragma once

#include <QGroupBox>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>
#include <QWidget>

#include <utility>

namespace planetcapture::ui {

// A compact, reusable section used inside crowded dock panels.  Unlike a
// checkable QGroupBox it actually removes the body from the layout while
// collapsed, so the remaining controls immediately gain the freed space.
class CollapsibleSection final : public QWidget {
public:
    CollapsibleSection(QString title, QWidget* content, QString objectName,
                       QString preferenceKey, bool initiallyExpanded,
                       QWidget* parent = nullptr)
        : QWidget(parent), title_(std::move(title)), content_(content),
          preferenceKey_(std::move(preferenceKey))
    {
        setObjectName(std::move(objectName));
        auto* sectionLayout = new QVBoxLayout(this);
        sectionLayout->setContentsMargins(0, 0, 0, 0);
        sectionLayout->setSpacing(2);

        toggle_ = new QPushButton(this);
        toggle_->setObjectName(this->objectName() + QStringLiteral("Toggle"));
        toggle_->setCheckable(true);
        toggle_->setStyleSheet(QStringLiteral(
            "QPushButton { text-align:left; padding:3px 6px; min-height:0; "
            "font-size:12px; font-weight:600; }"));
        sectionLayout->addWidget(toggle_);
        if (auto* group = qobject_cast<QGroupBox*>(content_)) {
            group->setTitle({});
            group->setCheckable(false);
        }
        sectionLayout->addWidget(content_);

        const bool expanded = QSettings{}.value(
            preferenceKey_, initiallyExpanded).toBool();
        toggle_->setChecked(expanded);
        applyState(expanded);
        QObject::connect(toggle_, &QPushButton::toggled, this,
                         [this](bool open) {
                             applyState(open);
                             QSettings{}.setValue(preferenceKey_, open);
                         });
    }

    [[nodiscard]] QPushButton* toggleButton() const noexcept { return toggle_; }
    [[nodiscard]] QWidget* contentWidget() const noexcept { return content_; }

private:
    void applyState(bool expanded)
    {
        toggle_->setText((expanded ? QStringLiteral("▼ ") : QStringLiteral("▶ ")) +
                         title_);
        toggle_->setToolTip(expanded ? tr("点击收起这一部分")
                                     : tr("点击展开这一部分"));
        content_->setVisible(expanded);
    }

    QString title_;
    QWidget* content_{};
    QString preferenceKey_;
    QPushButton* toggle_{};
};

} // namespace planetcapture::ui
