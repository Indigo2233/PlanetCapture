#include "target_planner_panel.hpp"
#include "horizons_parser.hpp"

#include <QDateTime>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMouseEvent>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QSplitter>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QUrlQuery>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <memory>
#include <optional>

namespace planetcapture::ui {
namespace {

struct CatalogEntry {
    const char* id;
    const char* name;
    const char* aliases;
    const char* type;
    double raHours;
    double decDegrees;
    double magnitude;
    const char* horizonsCommand;
    bool solarWarning;
};

// J2000 positions for the fixed objects. Moving objects are resolved for the
// current UTC instant by JPL Horizons when selected.
constexpr CatalogEntry kCatalog[] = {
    {"SUN", "太阳", "Sun", "太阳系", 0, 0, -26.74, "10", true},
    {"MOON", "月球", "Moon", "太阳系", 0, 0, -12.7, "301", false},
    {"MERCURY", "水星", "Mercury", "太阳系", 0, 0, 0, "199", false},
    {"VENUS", "金星", "Venus", "太阳系", 0, 0, -4.4, "299", false},
    {"MARS", "火星", "Mars", "太阳系", 0, 0, -1.5, "499", false},
    {"JUPITER", "木星", "Jupiter", "太阳系", 0, 0, -2.7, "599", false},
    {"SATURN", "土星", "Saturn", "太阳系", 0, 0, 0.5, "699", false},
    {"URANUS", "天王星", "Uranus", "太阳系", 0, 0, 5.7, "799", false},
    {"NEPTUNE", "海王星", "Neptune", "太阳系", 0, 0, 7.8, "899", false},
    {"PLUTO", "冥王星", "Pluto", "太阳系", 0, 0, 14.0, "999", false},
    {"CERES", "谷神星", "Ceres 1", "太阳系", 0, 0, 8.0, "DES=1;", false},
    {"VESTA", "灶神星", "Vesta 4", "太阳系", 0, 0, 6.0, "DES=4;", false},
    {"IO", "木卫一", "Io", "卫星", 0, 0, 5.0, "501", false},
    {"EUROPA", "木卫二", "Europa", "卫星", 0, 0, 5.3, "502", false},
    {"GANYMEDE", "木卫三", "Ganymede", "卫星", 0, 0, 4.6, "503", false},
    {"CALLISTO", "木卫四", "Callisto", "卫星", 0, 0, 5.7, "504", false},
    {"PHOBOS", "火卫一", "Phobos", "卫星", 0, 0, 11.3, "401", false},
    {"DEIMOS", "火卫二", "Deimos", "卫星", 0, 0, 12.4, "402", false},
    {"MIMAS", "土卫一", "Mimas", "卫星", 0, 0, 12.9, "601", false},
    {"ENCELADUS", "土卫二", "Enceladus", "卫星", 0, 0, 11.7, "602", false},
    {"TETHYS", "土卫三", "Tethys", "卫星", 0, 0, 10.2, "603", false},
    {"DIONE", "土卫四", "Dione", "卫星", 0, 0, 10.4, "604", false},
    {"RHEA", "土卫五", "Rhea", "卫星", 0, 0, 9.7, "605", false},
    {"TITAN", "土卫六", "Titan", "卫星", 0, 0, 8.4, "606", false},
    {"IAPETUS", "土卫八", "Iapetus", "卫星", 0, 0, 10.2, "608", false},
    {"MIRANDA", "天卫五", "Miranda", "卫星", 0, 0, 16.6, "705", false},
    {"ARIEL", "天卫一", "Ariel", "卫星", 0, 0, 14.4, "701", false},
    {"UMBRIEL", "天卫二", "Umbriel", "卫星", 0, 0, 15.3, "702", false},
    {"TITANIA", "天卫三", "Titania", "卫星", 0, 0, 13.9, "703", false},
    {"OBERON", "天卫四", "Oberon", "卫星", 0, 0, 14.1, "704", false},
    {"TRITON", "海卫一", "Triton", "卫星", 0, 0, 13.5, "801", false},
    {"NEREID", "海卫二", "Nereid", "卫星", 0, 0, 18.7, "802", false},
    {"POLARIS", "北极星", "Polaris alpha UMi", "恒星", 2.530301, 89.264109, 1.98, "", false},
    {"SIRIUS", "天狼星", "Sirius alpha CMa", "恒星", 6.752481, -16.716116, -1.46, "", false},
    {"CANOPUS", "老人星", "Canopus alpha Car", "恒星", 6.399197, -52.695661, -0.74, "", false},
    {"ARCTURUS", "大角星", "Arcturus alpha Boo", "恒星", 14.261021, 19.182417, -0.05, "", false},
    {"VEGA", "织女星", "Vega alpha Lyr", "恒星", 18.615649, 38.783689, 0.03, "", false},
    {"CAPELLA", "五车二", "Capella alpha Aur", "恒星", 5.278155, 45.997991, 0.08, "", false},
    {"RIGEL", "参宿七", "Rigel beta Ori", "恒星", 5.242298, -8.201640, 0.13, "", false},
    {"BETELGEUSE", "参宿四", "Betelgeuse alpha Ori", "恒星", 5.919529, 7.407064, 0.50, "", false},
    {"ALTAIR", "牛郎星", "Altair alpha Aql", "恒星", 19.846389, 8.868322, 0.76, "", false},
    {"ALDEBARAN", "毕宿五", "Aldebaran alpha Tau", "恒星", 4.598677, 16.509302, 0.85, "", false},
    {"ANTARES", "心宿二", "Antares alpha Sco", "恒星", 16.490128, -26.432002, 1.06, "", false},
    {"SPICA", "角宿一", "Spica alpha Vir", "恒星", 13.419883, -11.161322, 0.98, "", false},
    {"M31", "M31 仙女座星系", "NGC 224 Andromeda Galaxy", "星系", 0.712306, 41.269065, 3.44, "", false},
    {"M42", "M42 猎户座大星云", "NGC 1976 Orion Nebula", "星云", 5.588139, -5.391111, 4.0, "", false},
    {"M45", "M45 昴星团", "Pleiades Seven Sisters", "星团", 3.790000, 24.116700, 1.6, "", false},
    {"M13", "M13 武仙座球状星团", "NGC 6205", "星团", 16.694896, 36.461319, 5.8, "", false},
    {"M8", "M8 礁湖星云", "NGC 6523 Lagoon Nebula", "星云", 18.063333, -24.386667, 6.0, "", false},
    {"M16", "M16 鹰状星云", "NGC 6611 Eagle Nebula", "星云", 18.313333, -13.806667, 6.4, "", false},
    {"M20", "M20 三叶星云", "NGC 6514 Trifid Nebula", "星云", 18.041667, -23.033333, 6.3, "", false},
    {"M27", "M27 哑铃星云", "NGC 6853 Dumbbell Nebula", "行星状星云", 19.993333, 22.721111, 7.5, "", false},
    {"M33", "M33 三角座星系", "NGC 598 Triangulum Galaxy", "星系", 1.564139, 30.660194, 5.7, "", false},
    {"M51", "M51 涡状星系", "NGC 5194 Whirlpool Galaxy", "星系", 13.497972, 47.195258, 8.4, "", false},
    {"M57", "M57 环状星云", "NGC 6720 Ring Nebula", "行星状星云", 18.893083, 33.029175, 8.8, "", false},
    {"M81", "M81 波德星系", "NGC 3031 Bode Galaxy", "星系", 9.925883, 69.065294, 6.9, "", false},
    {"M82", "M82 雪茄星系", "NGC 3034 Cigar Galaxy", "星系", 9.931306, 69.679703, 8.4, "", false},
    {"M101", "M101 风车星系", "NGC 5457 Pinwheel Galaxy", "星系", 14.053500, 54.348750, 7.9, "", false},
    {"NGC7000", "NGC 7000 北美洲星云", "North America Nebula", "星云", 20.988056, 44.330000, 4.0, "", false},
    {"IC434", "IC 434 马头星云", "Horsehead Nebula Barnard 33", "星云", 5.683333, -2.450000, 6.8, "", false},
};

double wrapRa(double hours)
{
    hours = std::fmod(hours, 24.0);
    return hours < 0.0 ? hours + 24.0 : hours;
}

QString coordinateText(double ra, double dec)
{
    const int rh = static_cast<int>(std::floor(wrapRa(ra)));
    const int rm = static_cast<int>(std::floor((wrapRa(ra) - rh) * 60.0));
    const double rs = ((wrapRa(ra) - rh) * 60.0 - rm) * 60.0;
    const QChar sign = dec < 0 ? QLatin1Char('-') : QLatin1Char('+');
    const double absolute = std::abs(dec);
    const int dd = static_cast<int>(std::floor(absolute));
    const int dm = static_cast<int>(std::floor((absolute - dd) * 60.0));
    const double ds = ((absolute - dd) * 60.0 - dm) * 60.0;
    return QStringLiteral("%1:%2:%3  %4%5°%6′%7″")
        .arg(rh, 2, 10, QLatin1Char('0')).arg(rm, 2, 10, QLatin1Char('0'))
        .arg(rs, 0, 'f', 1).arg(sign).arg(dd, 2, 10, QLatin1Char('0'))
        .arg(dm, 2, 10, QLatin1Char('0')).arg(ds, 0, 'f', 0);
}

struct SatelliteSpec {
    const char* command;
    const char* name;
    double typicalMagnitude;
};

std::vector<SatelliteSpec> satellitesFor(const QString& primaryCommand)
{
    if (primaryCommand == QStringLiteral("499")) {
        return {{"401", "火卫一", 11.3}, {"402", "火卫二", 12.4}};
    }
    if (primaryCommand == QStringLiteral("599")) {
        return {{"501", "木卫一", 5.0}, {"502", "木卫二", 5.3},
                {"503", "木卫三", 4.6}, {"504", "木卫四", 5.7}};
    }
    if (primaryCommand == QStringLiteral("699")) {
        return {{"601", "土卫一", 12.9}, {"602", "土卫二", 11.7},
                {"603", "土卫三", 10.2}, {"604", "土卫四", 10.4},
                {"605", "土卫五", 9.7}, {"606", "土卫六", 8.4},
                {"608", "土卫八", 10.2}};
    }
    if (primaryCommand == QStringLiteral("799")) {
        return {{"705", "天卫五", 16.6}, {"701", "天卫一", 14.4},
                {"702", "天卫二", 15.3}, {"703", "天卫三", 13.9},
                {"704", "天卫四", 14.1}};
    }
    if (primaryCommand == QStringLiteral("899")) {
        return {{"801", "海卫一", 13.5}, {"802", "海卫二", 18.7}};
    }
    return {};
}

QUrl horizonsObserverUrl(const QString& command)
{
    QUrl url(QStringLiteral("https://ssd.jpl.nasa.gov/api/horizons.api"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("format"), QStringLiteral("json"));
    query.addQueryItem(QStringLiteral("COMMAND"), QStringLiteral("'%1'").arg(command));
    query.addQueryItem(QStringLiteral("OBJ_DATA"), QStringLiteral("'NO'"));
    query.addQueryItem(QStringLiteral("MAKE_EPHEM"), QStringLiteral("'YES'"));
    query.addQueryItem(QStringLiteral("EPHEM_TYPE"), QStringLiteral("'OBSERVER'"));
    query.addQueryItem(QStringLiteral("CENTER"), QStringLiteral("'500@399'"));
    const double jd = 2440587.5 +
        QDateTime::currentDateTimeUtc().toMSecsSinceEpoch() / 86'400'000.0;
    query.addQueryItem(QStringLiteral("TLIST"),
                       QStringLiteral("'%1'").arg(jd, 0, 'f', 8));
    query.addQueryItem(QStringLiteral("CAL_FORMAT"), QStringLiteral("'JD'"));
    query.addQueryItem(QStringLiteral("CSV_FORMAT"), QStringLiteral("'YES'"));
    query.addQueryItem(QStringLiteral("ANG_FORMAT"), QStringLiteral("'DEG'"));
    query.addQueryItem(QStringLiteral("QUANTITIES"), QStringLiteral("'1,9,13,14'"));
    url.setQuery(query);
    return url;
}

} // namespace

class TargetSkyChart final : public QWidget {
public:
    explicit TargetSkyChart(QWidget* parent = nullptr) : QWidget(parent)
    {
        setMinimumSize(420, 300);
        setMouseTracking(true);
    }

    void setSelection(double ra, double dec, const QString& name)
    {
        selection_ = QPointF(wrapRa(ra), std::clamp(dec, -90.0, 90.0));
        name_ = name;
        update();
    }
    void setField(double width, double height, double rotation)
    {
        fieldWidth_ = width; fieldHeight_ = height; rotation_ = rotation; update();
    }
    void setSolved(double ra, double dec, double width, double height, double rotation)
    {
        solved_ = QPointF(wrapRa(ra), std::clamp(dec, -90.0, 90.0));
        solvedWidth_ = width; solvedHeight_ = height; solvedRotation_ = rotation; update();
    }
    std::function<void(double, double)> picked;

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.fillRect(rect(), QColor(7, 15, 25));
        const QRectF sky = rect().adjusted(44, 24, -18, -34);
        p.setPen(QColor(42, 64, 82));
        for (int hour = 0; hour <= 24; hour += 2) {
            const double x = sky.left() + (24.0 - hour) / 24.0 * sky.width();
            p.drawLine(QPointF(x, sky.top()), QPointF(x, sky.bottom()));
            if (hour < 24) p.drawText(QPointF(x - 8, sky.bottom() + 18), QString::number(hour) + QLatin1Char('h'));
        }
        for (int dec = -60; dec <= 60; dec += 30) {
            const double y = sky.top() + (90.0 - dec) / 180.0 * sky.height();
            p.drawLine(QPointF(sky.left(), y), QPointF(sky.right(), y));
            p.drawText(QPointF(5, y + 4), QString::number(dec) + QChar(0x00b0));
        }
        p.setPen(QColor(110, 130, 146));
        p.drawRect(sky);
        for (const auto& entry : kCatalog) {
            if (*entry.horizonsCommand) continue;
            const auto point = map(entry.raHours, entry.decDegrees, sky);
            const double radius = std::clamp(4.0 - entry.magnitude * 0.25, 1.2, 4.5);
            p.setBrush(QColor(190, 218, 255)); p.setPen(Qt::NoPen);
            p.drawEllipse(point, radius, radius);
        }
        if (solved_) drawField(p, sky, *solved_, solvedWidth_, solvedHeight_,
                               solvedRotation_, QColor(102, 214, 255), Qt::DashLine);
        if (selection_) {
            drawField(p, sky, *selection_, fieldWidth_, fieldHeight_, rotation_,
                      QColor(255, 184, 70), Qt::SolidLine);
            const auto point = map(selection_->x(), selection_->y(), sky);
            p.setPen(QPen(QColor(255, 184, 70), 2));
            p.drawLine(point + QPointF(-8, 0), point + QPointF(8, 0));
            p.drawLine(point + QPointF(0, -8), point + QPointF(0, 8));
            p.drawText(point + QPointF(10, -8), name_);
        }
        p.setPen(QColor(135, 158, 176));
        p.drawText(QPointF(sky.left(), 16), tr("全天赤道坐标图 · 赤经从左向右递减（东在左）"));
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        const QRectF sky = rect().adjusted(44, 24, -18, -34);
        if (!sky.contains(event->position())) return;
        const double ra = wrapRa(24.0 - (event->position().x() - sky.left()) / sky.width() * 24.0);
        const double dec = 90.0 - (event->position().y() - sky.top()) / sky.height() * 180.0;
        if (picked) picked(ra, std::clamp(dec, -90.0, 90.0));
    }

private:
    static QPointF map(double ra, double dec, const QRectF& sky)
    {
        return {sky.left() + (24.0 - wrapRa(ra)) / 24.0 * sky.width(),
                sky.top() + (90.0 - dec) / 180.0 * sky.height()};
    }
    static void drawField(QPainter& p, const QRectF& sky, const QPointF& center,
                          double widthDegrees, double heightDegrees,
                          double rotation, const QColor& color, Qt::PenStyle style)
    {
        if (widthDegrees <= 0 || heightDegrees <= 0) return;
        const auto point = map(center.x(), center.y(), sky);
        const double cosineDec = std::max(0.08, std::abs(std::cos(center.y() * 3.14159265358979323846 / 180.0)));
        const QSizeF pixels(widthDegrees / 360.0 * sky.width() / cosineDec,
                            heightDegrees / 180.0 * sky.height());
        p.save(); p.translate(point); p.rotate(-rotation);
        p.setBrush(Qt::NoBrush); p.setPen(QPen(color, 2, style));
        p.drawRect(QRectF(QPointF(-pixels.width() / 2.0, -pixels.height() / 2.0), pixels));
        p.restore();
    }

    std::optional<QPointF> selection_;
    std::optional<QPointF> solved_;
    QString name_;
    double fieldWidth_{};
    double fieldHeight_{};
    double rotation_{};
    double solvedWidth_{};
    double solvedHeight_{};
    double solvedRotation_{};
};

TargetPlannerPanel::TargetPlannerPanel(QWidget* parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("targetPlannerPanel"));
    network_ = new QNetworkAccessManager(this);
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(10, 10, 10, 10);
    auto* title = new QLabel(tr("目标与星图"), this);
    title->setStyleSheet(QStringLiteral("font-size:20px;font-weight:600;"));
    auto* hint = new QLabel(tr("搜索本地常用目标或通过在线星表解析名称；星图上的橙框是按全局望远镜和当前相机计算的视场。"), this);
    hint->setWordWrap(true);
    root->addWidget(title); root->addWidget(hint);

    auto* splitter = new QSplitter(Qt::Horizontal, this);
    auto* controls = new QWidget(splitter);
    auto* left = new QVBoxLayout(controls);
    left->setContentsMargins(0, 0, 6, 0);
    auto* searchRow = new QHBoxLayout;
    search_ = new QLineEdit(controls);
    search_->setObjectName(QStringLiteral("targetSearch"));
    search_->setPlaceholderText(tr("名称、编号或别名，例如 M31、木星、NGC 7000"));
    auto* online = new QPushButton(tr("在线解析"), controls);
    online->setObjectName(QStringLiteral("targetOnlineResolve"));
    searchRow->addWidget(search_, 1); searchRow->addWidget(online);
    left->addLayout(searchRow);
    results_ = new QTableWidget(controls);
    results_->setObjectName(QStringLiteral("targetSearchResults"));
    results_->setColumnCount(5);
    results_->setHorizontalHeaderLabels({tr("目标"), tr("类型"), tr("赤经"), tr("赤纬"), tr("星等")});
    results_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    results_->setSelectionBehavior(QAbstractItemView::SelectRows);
    results_->setSelectionMode(QAbstractItemView::SingleSelection);
    results_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    left->addWidget(results_, 1);

    selectedName_ = new QLabel(tr("尚未选择目标"), controls);
    selectedName_->setObjectName(QStringLiteral("selectedTargetName"));
    selectedName_->setStyleSheet(QStringLiteral("font-weight:600;color:#ffbd5a;"));
    auto* form = new QFormLayout;
    ra_ = new QDoubleSpinBox(controls); ra_->setRange(0, 24); ra_->setDecimals(7); ra_->setSuffix(tr(" h"));
    dec_ = new QDoubleSpinBox(controls); dec_->setRange(-90, 90); dec_->setDecimals(7); dec_->setSuffix(QStringLiteral("°"));
    ra_->setObjectName(QStringLiteral("targetRightAscension"));
    dec_->setObjectName(QStringLiteral("targetDeclination"));
    fieldOfView_ = new QLabel(tr("视场：等待相机/光学参数"), controls);
    form->addRow(tr("当前目标"), selectedName_); form->addRow(tr("赤经"), ra_);
    form->addRow(tr("赤纬"), dec_); form->addRow(tr("相机视场"), fieldOfView_);
    left->addLayout(form);
    auto* actions = new QHBoxLayout;
    slewButton_ = new QPushButton(tr("指向并跟踪"), controls);
    centerButton_ = new QPushButton(tr("拍摄 · 解析 · 精确居中"), controls);
    slewButton_->setObjectName(QStringLiteral("targetSlewAndTrack"));
    centerButton_->setObjectName(QStringLiteral("targetClosedLoopCenter"));
    actions->addWidget(slewButton_); actions->addWidget(centerButton_, 1);
    left->addLayout(actions);
    status_ = new QLabel(tr("可从列表、星图或手动坐标选择目标。"), controls);
    status_->setObjectName(QStringLiteral("targetPlannerStatus")); status_->setWordWrap(true);
    left->addWidget(status_);

    chart_ = new TargetSkyChart(splitter);
    chart_->setObjectName(QStringLiteral("targetSkyChart"));
    splitter->addWidget(controls); splitter->addWidget(chart_);
    splitter->setStretchFactor(0, 0); splitter->setStretchFactor(1, 1);
    splitter->setSizes({440, 1000}); root->addWidget(splitter, 1);

    connect(search_, &QLineEdit::textChanged, this, [this] { filterCatalog(); });
    connect(search_, &QLineEdit::returnPressed, this, [this] {
        if (results_->rowCount() == 1) selectRow(0); else resolveOnline();
    });
    connect(online, &QPushButton::clicked, this, [this] { resolveOnline(); });
    connect(results_, &QTableWidget::cellDoubleClicked, this, [this](int row, int) { selectRow(row); });
    connect(results_, &QTableWidget::itemSelectionChanged, this, [this] {
        const auto ranges = results_->selectedRanges();
        if (!ranges.isEmpty()) selectRow(ranges.first().topRow());
    });
    connect(ra_, &QDoubleSpinBox::valueChanged, this, [this](double) {
        if (!resolving_) selectCoordinates(ra_->value(), dec_->value(), selectedNameText_);
    });
    connect(dec_, &QDoubleSpinBox::valueChanged, this, [this](double) {
        if (!resolving_) selectCoordinates(ra_->value(), dec_->value(), selectedNameText_);
    });
    connect(slewButton_, &QPushButton::clicked, this, [this] { runTargetAction(false); });
    connect(centerButton_, &QPushButton::clicked, this, [this] { runTargetAction(true); });
    chart_->picked = [this](double ra, double dec) {
        ++targetRequestGeneration_;
        selectedHorizonsCommand_.clear(); selectedSolarWarning_ = false;
        resolveSatellites({});
        selectCoordinates(ra, dec, tr("星图选点"));
    };
    filterCatalog();
}

void TargetPlannerPanel::setOpticsProvider(OpticsProvider provider)
{
    opticsProvider_ = std::move(provider); updateFieldOfView();
}
void TargetPlannerPanel::setSlewHandler(TargetAction handler) { slewHandler_ = std::move(handler); }
void TargetPlannerPanel::setCenterHandler(TargetAction handler) { centerHandler_ = std::move(handler); }
void TargetPlannerPanel::setSelectionHandler(SelectionHandler handler) { selectionHandler_ = std::move(handler); }
void TargetPlannerPanel::setSatelliteHandler(SatelliteHandler handler) { satelliteHandler_ = std::move(handler); }
void TargetPlannerPanel::setStatusHandler(StatusHandler handler) { statusHandler_ = std::move(handler); }
void TargetPlannerPanel::refreshOptics() { updateFieldOfView(); }

bool TargetPlannerPanel::selectTargetByName(const QString& name)
{
    const auto normalized = name.trimmed();
    // A capture-target change supersedes any in-flight lookup started by the
    // target page. Without this invalidation, a late reply for the previous
    // object could silently replace the newly selected object's coordinates.
    ++targetRequestGeneration_;
    resolving_ = false;
    slewButton_->setEnabled(true);
    centerButton_->setEnabled(true);
    if (normalized.isEmpty()) return false;
    const auto found = std::find_if(std::begin(kCatalog), std::end(kCatalog),
        [this, &normalized](const CatalogEntry& entry) {
            const auto displayName = tr(entry.name);
            const auto id = QString::fromLatin1(entry.id);
            const auto aliases = QString::fromUtf8(entry.aliases);
            return normalized.compare(displayName, Qt::CaseInsensitive) == 0 ||
                normalized.compare(id, Qt::CaseInsensitive) == 0 ||
                aliases.split(QLatin1Char(' '), Qt::SkipEmptyParts).contains(
                    normalized, Qt::CaseInsensitive) ||
                (!displayName.isEmpty() && normalized.startsWith(
                    displayName, Qt::CaseInsensitive));
        });
    if (found == std::end(kCatalog)) return false;

    // Preserve the unified capture target spelling (for example “太阳 Hα”)
    // while resolving it through the matching catalog object.
    selectedNameText_ = normalized;
    selectedHorizonsCommand_ = QString::fromUtf8(found->horizonsCommand);
    selectedSolarWarning_ = found->solarWarning;
    if (!selectedHorizonsCommand_.isEmpty()) {
        if (qEnvironmentVariableIsSet("PLANETCAPTURE_SOFTWARE_ONLY")) {
            resolveSatellites({});
            setStatus(tr("纯软件测试模式不访问在线历表；目标坐标尚未取得。"));
        } else {
            resolveSolarSystem(selectedHorizonsCommand_);
        }
    } else {
        resolveSatellites({});
        selectCoordinates(found->raHours, found->decDegrees,
                          selectedNameText_);
        setStatus(tr("已从内置星表取得统一目标坐标。"));
    }
    return true;
}

void TargetPlannerPanel::filterCatalog()
{
    const auto needle = search_->text().trimmed();
    results_->setRowCount(0);
    for (const auto& entry : kCatalog) {
        const auto haystack = QString::fromUtf8(entry.id) + QLatin1Char(' ') +
            tr(entry.name) + QLatin1Char(' ') + QString::fromUtf8(entry.aliases) +
            QLatin1Char(' ') + tr(entry.type);
        if (!needle.isEmpty() && !haystack.contains(needle, Qt::CaseInsensitive)) continue;
        const int row = results_->rowCount(); results_->insertRow(row);
        auto* name = new QTableWidgetItem(tr(entry.name));
        name->setData(Qt::UserRole, QString::fromUtf8(entry.id));
        name->setData(Qt::UserRole + 1, QString::fromUtf8(entry.horizonsCommand));
        name->setData(Qt::UserRole + 2, entry.solarWarning);
        name->setData(Qt::UserRole + 3, entry.raHours);
        name->setData(Qt::UserRole + 4, entry.decDegrees);
        results_->setItem(row, 0, name);
        results_->setItem(row, 1, new QTableWidgetItem(tr(entry.type)));
        results_->setItem(row, 2, new QTableWidgetItem(*entry.horizonsCommand ? tr("动态") : QString::number(entry.raHours, 'f', 5)));
        results_->setItem(row, 3, new QTableWidgetItem(*entry.horizonsCommand ? tr("动态") : QString::number(entry.decDegrees, 'f', 4)));
        results_->setItem(row, 4, new QTableWidgetItem(QString::number(entry.magnitude, 'f', 1)));
    }
}

void TargetPlannerPanel::selectRow(int row)
{
    auto* item = results_->item(row, 0); if (!item) return;
    selectedNameText_ = item->text(); selectedHorizonsCommand_ = item->data(Qt::UserRole + 1).toString();
    selectedSolarWarning_ = item->data(Qt::UserRole + 2).toBool();
    if (!selectedHorizonsCommand_.isEmpty()) resolveSolarSystem(selectedHorizonsCommand_);
    else {
        ++targetRequestGeneration_;
        resolveSatellites({});
        selectCoordinates(item->data(Qt::UserRole + 3).toDouble(),
                          item->data(Qt::UserRole + 4).toDouble(), selectedNameText_);
    }
}

void TargetPlannerPanel::selectCoordinates(double raHours, double decDegrees, const QString& name)
{
    resolving_ = true; ra_->setValue(wrapRa(raHours)); dec_->setValue(std::clamp(decDegrees, -90.0, 90.0)); resolving_ = false;
    if (!name.isEmpty()) selectedNameText_ = name;
    selectedName_->setText(QStringLiteral("%1 · %2").arg(selectedNameText_.isEmpty() ? tr("手动坐标") : selectedNameText_, coordinateText(ra_->value(), dec_->value())));
    chart_->setSelection(ra_->value(), dec_->value(), selectedNameText_);
    if (selectionHandler_) selectionHandler_(selectedNameText_, ra_->value(), dec_->value());
    updateFieldOfView();
}

void TargetPlannerPanel::resolveOnline()
{
    const auto query = search_->text().trimmed();
    if (query.isEmpty()) { setStatus(tr("请输入要解析的目标名称。"), true); return; }
    for (const auto& entry : kCatalog) {
        const auto haystack = QString::fromUtf8(entry.id) + QLatin1Char(' ') + tr(entry.name) + QLatin1Char(' ') + QString::fromUtf8(entry.aliases);
        if (haystack.contains(query, Qt::CaseInsensitive) && *entry.horizonsCommand) {
            selectedNameText_ = tr(entry.name); selectedSolarWarning_ = entry.solarWarning;
            selectedHorizonsCommand_ = QString::fromUtf8(entry.horizonsCommand);
            resolveSolarSystem(selectedHorizonsCommand_); return;
        }
    }
    resolveSesame(query);
}

void TargetPlannerPanel::resolveSolarSystem(const QString& command)
{
    const auto generation = ++targetRequestGeneration_;
    const auto requestedName = selectedNameText_;
    resolving_ = true;
    setStatus(tr("正在从 JPL Horizons 获取“%1”的当前历表…")
                  .arg(requestedName));
    slewButton_->setEnabled(false); centerButton_->setEnabled(false);
    auto* reply = network_->get(QNetworkRequest(horizonsObserverUrl(command)));
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, command, generation, requestedName] {
        const auto bytes = reply->readAll(); const auto networkError = reply->errorString();
        reply->deleteLater();
        if (generation != targetRequestGeneration_) return;
        resolving_ = false; slewButton_->setEnabled(true); centerButton_->setEnabled(true);
        if (bytes.isEmpty()) { setStatus(tr("JPL Horizons 请求失败：%1").arg(networkError), true); return; }
        const auto coordinates = parseHorizonsCoordinates(bytes);
        if (!coordinates) { setStatus(tr("JPL Horizons 没有返回可用坐标。"), true); return; }
        selectCoordinates(coordinates->x(), coordinates->y(), requestedName);
        resolveSatellites(command);
        setStatus(tr("已取得当前 UTC 的地心视位置；指向前请确认本地地平线和安全条件。"));
    });
}

void TargetPlannerPanel::resolveSatellites(const QString& primaryCommand)
{
    const auto specs = satellitesFor(primaryCommand);
    const auto generation = ++satelliteRequestGeneration_;
    if (specs.empty()) {
        if (satelliteHandler_) satelliteHandler_({});
        return;
    }
    auto results = std::make_shared<std::vector<TargetSatelliteEphemeris>>();
    auto remaining = std::make_shared<std::size_t>(specs.size());
    results->reserve(specs.size());
    for (const auto& spec : specs) {
        auto* reply = network_->get(QNetworkRequest(
            horizonsObserverUrl(QString::fromLatin1(spec.command))));
        connect(reply, &QNetworkReply::finished, this,
                [this, reply, generation, spec, results, remaining] {
            const auto coordinates = parseHorizonsCoordinates(reply->readAll());
            reply->deleteLater();
            if (generation != satelliteRequestGeneration_) return;
            if (coordinates) {
                results->push_back({QString::fromUtf8(spec.name),
                                    coordinates->x(), coordinates->y(),
                                    spec.typicalMagnitude});
            }
            if (--*remaining == 0 && satelliteHandler_) {
                std::sort(results->begin(), results->end(),
                    [](const auto& left, const auto& right) {
                        return left.magnitude < right.magnitude;
                    });
                satelliteHandler_(std::move(*results));
            }
        });
    }
}

void TargetPlannerPanel::resolveSesame(const QString& queryText)
{
    if (resolving_) return; resolving_ = true; setStatus(tr("正在通过 CDS Sesame 解析星表名称…"));
    QUrl url(QStringLiteral("https://cds.unistra.fr/cgi-bin/nph-sesame/-oxp/SNV?%1").arg(QString::fromUtf8(QUrl::toPercentEncoding(queryText))));
    auto* reply = network_->get(QNetworkRequest(url));
    connect(reply, &QNetworkReply::finished, this, [this, reply, queryText] {
        const auto text = QString::fromUtf8(reply->readAll()); const auto networkError = reply->errorString();
        reply->deleteLater(); resolving_ = false;
        const QRegularExpression raExpression(QStringLiteral("<jradeg>([-+0-9.]+)</jradeg>"));
        const QRegularExpression decExpression(QStringLiteral("<jdedeg>([-+0-9.]+)</jdedeg>"));
        const auto raMatch = raExpression.match(text), decMatch = decExpression.match(text);
        if (!raMatch.hasMatch() || !decMatch.hasMatch()) {
            setStatus(tr("CDS Sesame 未找到“%1”：%2").arg(queryText, networkError), true); return;
        }
        selectedNameText_ = queryText; selectedHorizonsCommand_.clear(); selectedSolarWarning_ = false;
        resolveSatellites({});
        selectCoordinates(raMatch.captured(1).toDouble() / 15.0, decMatch.captured(1).toDouble(), queryText);
        setStatus(tr("已通过在线星表解析目标（ICRS/J2000）。"));
    });
}

void TargetPlannerPanel::runTargetAction(bool closedLoop)
{
    if (selectedSolarWarning_) {
        const auto answer = QMessageBox::warning(this, tr("太阳指向安全确认"),
            tr("指向太阳可能造成永久性眼睛与设备损伤。仅在已安装合格的全口径太阳滤镜、确认光路安全且无人目视接近目镜时继续。"),
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
        if (answer != QMessageBox::Yes) return;
    }
    const auto& handler = closedLoop ? centerHandler_ : slewHandler_;
    if (!handler) { setStatus(tr("尚未连接可控制的赤道仪。"), true); return; }
    slewButton_->setEnabled(false); centerButton_->setEnabled(false);
    setStatus(closedLoop ? tr("正在指向，并将用当前相机画面反复解析校正…") : tr("正在指向并打开跟踪…"));
    handler(ra_->value(), dec_->value(), [this, closedLoop](bool success, const QString& error) {
        slewButton_->setEnabled(true); centerButton_->setEnabled(true);
        setStatus(success ? (closedLoop ? tr("目标已通过拍摄与解析闭环居中。") : tr("目标指向完成，跟踪已打开。")) : error, !success);
    });
}

void TargetPlannerPanel::slewSunForAutomation(std::function<void(bool, const QString&)> completion)
{
    if (!slewHandler_ || resolving_) {
        completion(false, tr("指向页正忙或赤道仪不可用"));
        return;
    }
    if (qEnvironmentVariableIsSet("PLANETCAPTURE_SOFTWARE_ONLY")) {
        completion(false, tr("软件测试模式禁止在线太阳指向"));
        return;
    }
    resolving_ = true;
    slewButton_->setEnabled(false); centerButton_->setEnabled(false);
    const auto generation = ++targetRequestGeneration_;
    auto request = QNetworkRequest(horizonsObserverUrl(QStringLiteral("10")));
    request.setTransferTimeout(30'000);
    auto* reply = network_->get(request);
    connect(reply, &QNetworkReply::finished, this,
        [this, reply, generation, completion = std::move(completion)] {
            const auto coordinates = parseHorizonsCoordinates(reply->readAll());
            const bool networkOk = reply->error() == QNetworkReply::NoError;
            reply->deleteLater();
            resolving_ = false;
            slewButton_->setEnabled(true); centerButton_->setEnabled(true);
            if (generation != targetRequestGeneration_ || !networkOk || !coordinates) {
                completion(false, tr("太阳历表获取失败或目标已改变，未移动赤道仪"));
                return;
            }
            selectedNameText_ = tr("太阳");
            selectedHorizonsCommand_ = QStringLiteral("10");
            selectedSolarWarning_ = true;
            selectCoordinates(coordinates->x(), coordinates->y(), selectedNameText_);
            slewHandler_(coordinates->x(), coordinates->y(), completion);
        });
}

void TargetPlannerPanel::updateFieldOfView()
{
    if (!opticsProvider_) return;
    const auto [pixel, focal, width, height] = opticsProvider_();
    if (pixel <= 0 || focal <= 0 || width == 0 || height == 0) {
        fieldOfView_->setText(tr("等待相机帧及全局光学参数")); chart_->setField(0, 0, 0); return;
    }
    const double fieldWidth = 2.0 * std::atan(width * pixel / 2000.0 / focal) * 180.0 / 3.14159265358979323846;
    const double fieldHeight = 2.0 * std::atan(height * pixel / 2000.0 / focal) * 180.0 / 3.14159265358979323846;
    fieldOfView_->setText(tr("%1° × %2° · %3 × %4 px · %5 μm/px")
        .arg(fieldWidth, 0, 'f', 3).arg(fieldHeight, 0, 'f', 3).arg(width).arg(height).arg(pixel, 0, 'f', 2));
    chart_->setField(fieldWidth, fieldHeight, 0);
}

void TargetPlannerPanel::setPlateSolution(const PlateSolveResult& solution)
{
    if (!solution.success) return;
    double width = 0, height = 0;
    if (opticsProvider_) {
        const auto [pixel, focal, frameWidth, frameHeight] = opticsProvider_();
        Q_UNUSED(pixel); Q_UNUSED(focal);
        width = solution.pixelScaleArcseconds * frameWidth / 3600.0;
        height = solution.pixelScaleArcseconds * frameHeight / 3600.0;
    }
    chart_->setSolved(solution.rightAscensionHours, solution.declinationDegrees,
                      width, height, solution.rotationDegrees);
}

void TargetPlannerPanel::setStatus(const QString& message, bool error)
{
    status_->setText(message);
    status_->setStyleSheet(error ? QStringLiteral("color:#ff7366;") : QString{});
    if (statusHandler_) statusHandler_(message, error);
}

} // namespace planetcapture::ui
