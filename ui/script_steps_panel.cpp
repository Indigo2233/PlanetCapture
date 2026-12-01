#include "script_steps_panel.hpp"
#include "script_drag_views.hpp"

#include <QDateTime>
#include <QEvent>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTextCursor>
#include <QVBoxLayout>
#include <algorithm>

namespace planetcapture::ui {
namespace {
const QRegularExpression commandLine(QStringLiteral(R"(^(\s*)([^\s#]+)(\s*)([^#]*?)(\s*(?:#.*)?)$)"));

struct ScriptPart {
    const char* category;
    const char* title;
    const char* snippet;
    const char* arguments{};
};

const ScriptPart parts[] = {
    {"拍摄", "按帧录像", "CAPTURE_FRAMES 3000", "帧数"},
    {"拍摄", "按秒录像", "CAPTURE_SECONDS 10", "时长（秒）"},
    {"拍摄", "按容量录像", "CAPTURE_MB 1024", "容量（MiB）"},
    {"相机", "曝光", "EXPOSURE_US 10000", "曝光时间（微秒）"},
    {"相机", "增益", "GAIN 100", "增益"},
    {"相机", "目标帧率", "FPS 40", "目标帧率（FPS）"},
    {"相机", "像素合并", "BINNING 2", "合并倍数"},
    {"相机", "设置 ROI", "ROI 0 0 640 480", "起点 X Y、宽、高（像素）"},
    {"相机", "最大 ROI", "MAX_ROI"},
    {"滤镜轮", "切换滤镜", "FILTER 0", "槽位（从 0 开始）"},
    {"电调焦", "移动到指定位置", "FOCUS 12000", "绝对位置（步）"},
    {"赤道仪", "常用天体指向", "TARGET M42", "天体名称"},
    {"赤道仪", "RA/Dec 指向", "SLEW 5.588139 -5.391111", "赤经（小时）、赤纬（度）"},
    {"赤道仪", "目标居中", "CENTER"},
    {"赤道仪", "开启跟踪", "TRACKING ON", "跟踪开关"},
    {"赤道仪", "关闭跟踪", "TRACKING OFF", "跟踪开关"},
    {"赤道仪", "恒星跟踪速率", "TRACK_RATE SIDEREAL", "跟踪速率"},
    {"赤道仪", "月球跟踪速率", "TRACK_RATE LUNAR", "跟踪速率"},
    {"赤道仪", "太阳跟踪速率", "TRACK_RATE SOLAR", "跟踪速率"},
    {"赤道仪", "解除驻停", "UNPARK"},
    {"赤道仪", "中止指向", "ABORT_SLEW"},
    {"赤道仪", "驻停", "PARK"},
    {"导星", "PHD2 抖动", "DITHER 1.5", "距离（像素）"},
    {"导星", "等待导星", "WAIT_GUIDING 45000", "超时（毫秒）"},
    {"指令集", "顺序指令集", "GROUP Sequence", "指令集名称"},
    {"指令集", "并行指令集", "PARALLEL Devices", "可并行放入不同附属设备的动作与等待"},
    {"循环条件", "重复指定次数", "REPEAT 2", "次数"},
    {"循环条件", "循环直到 UTC 时刻", "UNTIL_UTC", "UTC 日期时间（每轮开始时判断）"},
    {"触发器", "每完成 N 段拍摄", "ON_CAPTURE 2", "每 N 段成功录像后执行块内动作"},
    {"触发器", "每执行 N 次切换滤镜", "ON_FILTER 1", "每 N 次成功执行滤镜步骤后执行块内动作"},
    {"旋转器", "旋转到指定角度", "ROTATE 90", "绝对角度（°）"},
    {"圆顶", "打开天窗", "DOME_OPEN"},
    {"圆顶", "关闭天窗", "DOME_CLOSE"},
    {"圆顶", "回零", "DOME_HOME"},
    {"圆顶", "驻停圆顶", "DOME_PARK"},
    {"圆顶", "转到方位角", "DOME_AZ 180", "方位角（°）"},
    {"平场设备", "打开镜盖", "COVER_OPEN"},
    {"平场设备", "关闭镜盖", "COVER_CLOSE"},
    {"平场设备", "设置平场灯亮度", "FLAT_ON 50", "设备亮度值"},
    {"平场设备", "关闭平场灯", "FLAT_OFF"},
    {"开关", "设置开关通道值", "SWITCH_VALUE 0 1", "通道编号、值"},
    {"流程控制", "循环次数", "CYCLES 1", "整个脚本的循环次数"},
    {"流程控制", "失败重试", "RETRIES 3", "后续步骤的最大尝试次数"},
    {"等待与安全", "等待", "WAIT_SECONDS 1", "时长（秒）"},
    {"等待与安全", "等待目标高度", "WAIT_ALTITUDE 30 3600000", "最低高度（度）、超时（毫秒）"},
    {"等待与安全", "等待指定 UTC 时间", "WAIT_TIME", "UTC 日期时间"},
    {"等待与安全", "确认安全", "IF_SAFE 30000", "超时（毫秒）"},
    {"等待与安全", "等待设备属性", "WAIT_DEVICE Focuser IsMoving false 30000", "设备、属性、期望值、超时（毫秒）"}
};

bool beginsBlock(const QString& command)
{
    return command == "GROUP" || command == "PARALLEL" || command == "REPEAT" ||
           command == "UNTIL_UTC" || command == "ON_CAPTURE" || command == "ON_FILTER";
}

QString keyword(const QString& line)
{
    return commandLine.match(line).captured(2).toUpper();
}

int lastBlockRow(const QStringList& lines, int row)
{
    if (!beginsBlock(keyword(lines.at(row)))) return row;
    int depth = 1;
    for (int i = row+1; i < lines.size(); ++i) {
        const auto cmd = keyword(lines.at(i));
        if (beginsBlock(cmd)) ++depth;
        else if (cmd == "END" && --depth == 0) return i;
    }
    return row;
}

QString commandOf(const ScriptPart& part)
{
    return QString::fromLatin1(part.snippet).section(' ', 0, 0);
}
}

ScriptStepsPanel::ScriptStepsPanel(QPlainTextEdit* source, QWidget* parent)
    : QWidget(parent), source_(source)
{
    auto* layout = new QVBoxLayout(this);
    auto* split = new QSplitter(Qt::Horizontal, this);
    split->setChildrenCollapsible(false);
    layout->addWidget(split);
    auto* editor = new QWidget(split);
    auto* editorLayout = new QVBoxLayout(editor);
    editorLayout->setContentsMargins(0, 0, 4, 0);
    editorLayout->addWidget(new QLabel(tr("执行顺序"), editor));
    auto* table = new ScriptStepsTable(source, editor);
    steps_ = table;
    steps_->setObjectName("sequenceStepsTable");
    steps_->setHorizontalHeaderLabels({tr("动作"), tr("参数（双击编辑）"), tr("备注")});
    steps_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    steps_->setSelectionBehavior(QAbstractItemView::SelectRows);
    steps_->setSelectionMode(QAbstractItemView::SingleSelection);
    steps_->setAlternatingRowColors(true);
    steps_->setMinimumWidth(210);
    editorLayout->addWidget(steps_, 1);
    auto* tools = new QHBoxLayout;
    up_ = new QPushButton(tr("上移"), editor);
    down_ = new QPushButton(tr("下移"), editor);
    remove_ = new QPushButton(tr("删除步骤"), editor);
    up_->setObjectName("sequenceStepUp");
    down_->setObjectName("sequenceStepDown");
    remove_->setObjectName("sequenceStepRemove");
    for (auto* button : {up_, down_, remove_}) tools->addWidget(button);
    tools->addStretch();
    editorLayout->addLayout(tools);

    auto* library = new QWidget(split);
    library->setMinimumWidth(190);
    auto* side = new QVBoxLayout(library);
    side->setContentsMargins(6, 0, 0, 0);
    side->addWidget(new QLabel(tr("部件库"), library));
    auto* search = new QLineEdit(library);
    search->setObjectName("sequencePartSearch");
    search->setPlaceholderText(tr("搜索部件、类别或指令"));
    search->setClearButtonEnabled(true);
    side->addWidget(search);
    auto* tree = new ScriptPartTree(table->partFormat(), library);
    tree->setObjectName("sequencePartLibrary");
    tree->setHeaderHidden(true);
    tree->setUniformRowHeights(true);
    tree->setIndentation(16);
    tree->setAccessibleName(tr("脚本部件库"));
    tree->setToolTip(tr("拖到左侧插入线，或双击添加到选中步骤之后"));
    side->addWidget(tree, 1);
    auto* argumentLabel = new QLabel(library);
    argumentLabel->setWordWrap(true);
    auto* args = new QLineEdit(library);
    args->setObjectName("sequenceActionArguments");
    argumentLabel->setBuddy(args);
    auto* insert = new QPushButton(tr("插入到序列"), library);
    insert->setObjectName("sequenceInsertActionButton");
    side->addWidget(argumentLabel);
    side->addWidget(args);
    side->addWidget(insert);

    QTreeWidgetItem* group = nullptr;
    const auto collapsed = QSettings{}.value("sequence/partsCollapsed").toStringList();
    for (const auto& part : parts) {
        const auto category = tr(part.category);
        if (!group || group->text(0) != category) {
            group = new QTreeWidgetItem(tree, {category});
            group->setFlags(Qt::ItemIsEnabled);
            auto font = group->font(0);
            font.setBold(true);
            group->setFont(0, font);
            group->setBackground(0, QColor("#30363f"));
            group->setForeground(0, QColor("#e2eaf2"));
            group->setExpanded(!collapsed.contains(category));
        }
        auto* leaf = new QTreeWidgetItem(group, {tr(part.title)});
        leaf->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled);
        leaf->setData(0, Qt::UserRole, QString::fromLatin1(part.snippet));
        leaf->setData(0, Qt::UserRole + 1, part.arguments ? tr(part.arguments) : QString{});
        leaf->setToolTip(0, QString::fromLatin1(part.snippet));
    }

    auto selectPart = [tree, args, argumentLabel, insert] {
        const auto* item = tree->currentItem();
        const bool leaf = item && item->parent() && !item->isHidden() && !item->parent()->isHidden();
        auto snippet = leaf ? item->data(0, Qt::UserRole).toString() : QString{};
        auto parameters = snippet.section(' ', 1);
        if (snippet == "WAIT_TIME" || snippet == "UNTIL_UTC") parameters = QDateTime::currentDateTimeUtc().addSecs(3600).toString(Qt::ISODate);
        insert->setEnabled(leaf);
        args->setText(parameters);
        args->setEnabled(!parameters.isEmpty());
        args->setPlaceholderText(leaf ? QObject::tr("无需参数") : QString{});
        argumentLabel->setText(leaf && !parameters.isEmpty()
            ? item->data(0, Qt::UserRole + 1).toString() : QObject::tr("参数"));
    };
    connect(tree, &QTreeWidget::currentItemChanged, this, selectPart);
    tree->commandFor = [tree, args](const QTreeWidgetItem* leaf) -> QString {
        if (!leaf || !leaf->parent() || leaf->isHidden() || leaf != tree->currentItem()) return {};
        auto command = leaf->data(0, Qt::UserRole).toString().section(' ', 0, 0);
        const bool block = beginsBlock(command);
        if (!args->text().trimmed().isEmpty()) command += ' ' + args->text().trimmed();
        if (block) command += "\nEND";
        return command;
    };
    auto insertSelected = [this, tree] {
        const int row = steps_->currentRow();
        insertStep(row >= 0 ? row + 1 : steps_->rowCount(), tree->commandFor(tree->currentItem()));
    };
    connect(insert, &QPushButton::clicked, this, insertSelected);
    connect(tree, &QTreeWidget::itemDoubleClicked, this, [insertSelected](QTreeWidgetItem* item) {
        if (item->parent()) insertSelected();
    });
    connect(args, &QLineEdit::returnPressed, insert, &QPushButton::click);
    auto saveExpansion = [tree, search] {
        if (!search->text().trimmed().isEmpty()) return;
        QStringList closed;
        for (int i=0; i<tree->topLevelItemCount(); ++i) {
            const auto* group = tree->topLevelItem(i);
            if (!group->isExpanded()) closed << group->text(0);
        }
        QSettings{}.setValue("sequence/partsCollapsed", closed);
    };
    connect(tree, &QTreeWidget::itemCollapsed, this, saveExpansion);
    connect(tree, &QTreeWidget::itemExpanded, this, saveExpansion);
    connect(search, &QLineEdit::textChanged, this, [tree, selectPart](const QString& text) {
        const auto query = text.trimmed();
        const auto closed = QSettings{}.value("sequence/partsCollapsed").toStringList();
        QTreeWidgetItem* first = nullptr;
        const QSignalBlocker blocker(tree);
        for (int i=0; i<tree->topLevelItemCount(); ++i) {
            auto* group = tree->topLevelItem(i);
            bool matchesGroup = group->text(0).contains(query, Qt::CaseInsensitive);
            bool any = false;
            for (int j=0; j<group->childCount(); ++j) {
                auto* part = group->child(j);
                const bool visible = matchesGroup || part->text(0).contains(query, Qt::CaseInsensitive) ||
                    part->data(0, Qt::UserRole).toString().contains(query, Qt::CaseInsensitive);
                part->setHidden(!visible);
                if (visible && !first) first = part;
                any |= visible;
            }
            group->setHidden(!any);
            group->setExpanded(!query.isEmpty() || !closed.contains(group->text(0)));
        }
        const auto* current = tree->currentItem();
        if (!current || !current->parent() || current->isHidden()) {
            tree->setCurrentItem(first);
            selectPart();
        }
    });
    tree->setCurrentItem(tree->topLevelItem(0)->child(0));
    split->setStretchFactor(0, 1);
    split->setStretchFactor(1, 0);
    split->setSizes({820, 300});
    split->restoreState(QSettings{}.value("sequence/partsSplitter").toByteArray());
    connect(split, &QSplitter::splitterMoved, this, [split] {
        QSettings{}.setValue("sequence/partsSplitter", split->saveState());
    });
    table->insertStep = [this](int index, const QString& command) { insertStep(index, command); };
    table->moveStep = [this](int from, int to) { moveStep(from, to); };
    connect(up_, &QPushButton::clicked, this, [this] { moveStep(steps_->currentRow(), steps_->currentRow()-1); });
    connect(down_, &QPushButton::clicked, this, [this] {
        const int row = steps_->currentRow();
        if (row >= 0) moveStep(row, lastBlockRow(source_->toPlainText().split('\n'), row)+1);
    });
    connect(remove_, &QPushButton::clicked, this, [this] {
        const int index = steps_->currentRow();
        if (index < 0 || source_->isReadOnly()) return;
        auto lines = source_->toPlainText().split('\n');
        if (keyword(lines.at(index)) == "END") return;
        const auto last = lastBlockRow(lines, index);
        for (int i = last; i >= index; --i) lines.removeAt(i);
        applyLines(lines, index);
    });
    connect(steps_, &QTableWidget::currentCellChanged, this, [this] { updateButtons(); });
    connect(steps_, &QTableWidget::cellChanged, this, [this](int row, int column) {
        if (column != 1 || source_->isReadOnly()) return;
        auto lines = source_->toPlainText().split('\n');
        const auto match = commandLine.match(lines.at(row));
        if (!match.hasMatch()) return;
        const auto value = steps_->item(row, column)->text().trimmed();
        auto suffix = match.captured(5);
        if (suffix.startsWith('#')) suffix.prepend(' ');
        lines[row] = match.captured(1) + match.captured(2) +
                     (value.isEmpty() ? QString{} : ' ' + value) + suffix;
        applyLines(lines, row);
    });
    source_->installEventFilter(this);
    connect(source_, &QPlainTextEdit::textChanged, this, [this] {
        if (isVisible()) reload();
    });
    reload();
}

void ScriptStepsPanel::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    reload();
}

bool ScriptStepsPanel::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == source_ && event->type() == QEvent::ReadOnlyChange)
        setEnabled(!source_->isReadOnly());
    return QWidget::eventFilter(watched, event);
}

void ScriptStepsPanel::reload()
{
    const int selected = steps_->currentRow();
    auto lines = source_->toPlainText().split('\n');
    if (!lines.isEmpty() && lines.last().isEmpty()) lines.removeLast();
    const QSignalBlocker blocker(steps_);
    steps_->setRowCount(lines.size());
    int depth = 0;
    for (int row = 0; row < lines.size(); ++row) {
        const auto& line = lines.at(row);
        const auto match = commandLine.match(line);
        const auto cmd = match.captured(2).toUpper();
        const auto args = match.captured(4).trimmed();
        QString name = cmd;
        if (cmd == "WAIT") name = tr("等待（毫秒）");
        if (cmd == "CAPTURE") name = tr("按毫秒录像");
        bool expectsArgs = true;
        for (const auto& part : parts) {
            if (cmd != commandOf(part)) continue;
            if (cmd == "TRACKING") name = tr("跟踪开关");
            else if (cmd == "TRACK_RATE") name = tr("跟踪速率");
            else name = tr(part.title);
            expectsArgs = part.arguments != nullptr;
            break;
        }
        const auto note = line.section('#', 1).trimmed();
        if (!match.hasMatch()) name = note.isEmpty() ? tr("空行") : tr("注释");
        if (cmd == "END") {
            depth = std::max(0, depth - 1);
            name = tr("└ 结束");
            expectsArgs = false;
        }
        const bool block = beginsBlock(cmd);
        auto* action = new QTableWidgetItem(QString(depth*3, QChar(0x2002)) +
            (block ? QStringLiteral("┌ ") : QString{}) + name);
        if (block || cmd == "END") {
            auto font = action->font();
            font.setBold(block);
            action->setFont(font);
            action->setForeground(QColor("#77baff"));
        }
        if (block) ++depth;
        action->setToolTip(line);
        action->setFlags(action->flags() & ~Qt::ItemIsEditable);
        steps_->setItem(row, 0, action);
        auto* parameters = new QTableWidgetItem(args);
        if (!match.hasMatch() || !expectsArgs) parameters->setFlags(parameters->flags() & ~Qt::ItemIsEditable);
        steps_->setItem(row, 1, parameters);
        auto* comment = new QTableWidgetItem(note);
        comment->setFlags(comment->flags() & ~Qt::ItemIsEditable);
        steps_->setItem(row, 2, comment);
    }
    if (selected >= 0 && steps_->rowCount()) steps_->selectRow(std::min(selected, steps_->rowCount() - 1));
    updateButtons();
}

void ScriptStepsPanel::updateButtons()
{
    const int row = steps_->currentRow();
    const auto lines = source_->toPlainText().split('\n');
    const bool movable = row >= 0 && row < lines.size() && keyword(lines[row]) != "END";
    up_->setEnabled(movable && row > 0);
    down_->setEnabled(movable && lastBlockRow(lines,row) + 1 < steps_->rowCount());
    remove_->setEnabled(movable);
}

void ScriptStepsPanel::insertStep(int index, const QString& command)
{
    if (source_->isReadOnly() || command.isEmpty() || index < 0 || index > steps_->rowCount()) return;
    auto lines = source_->toPlainText().split('\n');
    lines.insert(index, command);
    applyLines(lines, index);
}

void ScriptStepsPanel::moveStep(int row, int target)
{
    if (source_->isReadOnly() || row == target || row < 0 || row >= steps_->rowCount() ||
        target < 0 || target >= steps_->rowCount()) return;
    auto lines = source_->toPlainText().split('\n');
    if (keyword(lines.at(row)) == "END") return;
    const int last = lastBlockRow(lines, row);
    if (target > row && target <= last) return;
    const QStringList moved = lines.mid(row, last-row+1);
    for (int i = last; i >= row; --i) lines.removeAt(i);
    if (target > last) target -= last-row;
    for (int i=0; i<moved.size(); ++i) lines.insert(target+i, moved[i]);
    if (lines.last().isEmpty() && !source_->toPlainText().endsWith('\n')) lines.append(QString{});
    applyLines(lines, target);
}

void ScriptStepsPanel::applyLines(const QStringList& lines, int selected)
{
    QTextCursor cursor(source_->document());
    cursor.select(QTextCursor::Document);
    cursor.insertText(lines.join('\n'));
    if (steps_->rowCount()) steps_->selectRow(std::min(selected, steps_->rowCount() - 1));
}

}
