#include "AutoGridAcceptanceTest.h"

#include <cmath>
#include <memory>

#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QScopeGuard>
#include <QtTest/QTest>

#include "CameraCalc.h"
#include "MissionController.h"
#include "MissionItem.h"
#include "MissionSettingsItem.h"
#include "PlanMasterController.h"
#include "QGroundControlQmlGlobal.h"
#include "QmlObjectListModel.h"
#include "SpeedSection.h"
#include "SurveyComplexItem.h"
#include "TagGridTestPlan.h"
#include "VisualMissionItem.h"

namespace {

const QString acceptanceRefDir = QStringLiteral(":/unittest/autogrid_ref/");
// 1e-7 degrees is ~1 cm, and MISSION_ITEM_INT's resolution
constexpr double ACCEPTANCE_LATLON_TOLERANCE_DEG = 1e-7;

/// A plan loaded the way File → Open loads one: a Plan-view PlanMasterController with no vehicle
std::unique_ptr<PlanMasterController> acceptanceLoadPlan(const QString& path)
{
    auto plan = std::make_unique<PlanMasterController>();
    plan->setFlyView(false);
    plan->start();
    plan->loadFromFile(path);
    return plan;
}

SurveyComplexItem* acceptanceSurvey(PlanMasterController* plan)
{
    QmlObjectListModel* const visualItems = plan->missionController()->visualItems();
    for (int i = 0; i < visualItems->count(); i++) {
        if (auto survey = visualItems->value<SurveyComplexItem*>(i)) {
            return survey;
        }
    }
    return nullptr;
}

QJsonObject acceptanceExpected(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return QJsonObject();
    }
    return QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("autoGridExpected")).toObject();
}

TagGridPath::Params acceptanceParams(const QJsonObject& expected)
{
    TagGridPath::Params params;
    params.origin = QGeoCoordinate(expected[QStringLiteral("originLat")].toDouble(),
                                   expected[QStringLiteral("originLon")].toDouble());
    params.headingDeg = expected[QStringLiteral("headingDeg")].toDouble();
    params.altitudeM = expected[QStringLiteral("altitudeM")].toDouble();
    params.widthM = expected[QStringLiteral("widthM")].toDouble();
    params.depthM = expected[QStringLiteral("depthM")].toDouble();
    params.spacingM = expected[QStringLiteral("spacingM")].toDouble();
    params.cruiseSpeedMS = expected[QStringLiteral("speedMS")].toDouble();
    params.turnaroundM = expected[QStringLiteral("turnaroundM")].toDouble();
    params.alternateTransects = expected[QStringLiteral("alternateTransects")].toBool();
    params.startSide = (expected[QStringLiteral("startSide")].toString() == QStringLiteral("Right"))
                           ? TagGridPath::StartSide::Right
                           : TagGridPath::StartSide::Left;
    params.laneDirection = (expected[QStringLiteral("laneDirection")].toString() == QStringLiteral("Along"))
                               ? TagGridPath::LaneDirection::Along
                               : TagGridPath::LaneDirection::Across;
    return params;
}

bool acceptanceSameParam(double a, double b)
{
    return (std::isnan(a) && std::isnan(b)) || (a == b);
}

/// The mission without the camera mode QGC adds to a plan for a Survey. A tag grid has no camera to set.
QList<MissionItem*> acceptanceWithoutCameraMode(const QList<MissionItem*>& items)
{
    QList<MissionItem*> kept;
    for (MissionItem* const item : items) {
        if (item->command() != MAV_CMD_SET_CAMERA_MODE) {
            kept.append(item);
        }
    }
    return kept;
}

}  // namespace

void AutoGridAcceptanceTest::_matchesReferencePlan_data()
{
    QTest::addColumn<QString>("file");

    for (const char* name : {"psi000_left", "psi090_right", "psi225_left", "psi037.5_left_w120_d125_s25_v5",
                             "psi300_right_no_alternate", "along_psi000_left", "along_psi142_right",
                             "along_psi225_left_w140_d85_no_alternate", "along_psi300_right_w75_s25_v5"}) {
        QTest::newRow(name) << QStringLiteral("%1%2.plan").arg(acceptanceRefDir, QString::fromLatin1(name));
    }
}

void AutoGridAcceptanceTest::_matchesReferencePlan()
{
    QFETCH(QString, file);

    const QJsonObject expected = acceptanceExpected(file);
    QVERIFY2(!expected.isEmpty(), qPrintable(file));
    const TagGridPath::Params params = acceptanceParams(expected);

    // QGC's side: the reference plan through File → Open's loader. It holds a lead-in waypoint, a stock Survey, a
    // lead-out waypoint and a return waypoint (along the heading: the Survey and the return waypoint).
    const std::unique_ptr<PlanMasterController> plan = acceptanceLoadPlan(file);
    SurveyComplexItem* const survey = acceptanceSurvey(plan.get());
    QVERIFY2(survey, "the reference plan has no survey");

    // A loaded survey flies the items stored in the file, and these files store none: regenerate them from the file's
    // options with the Plan view's "rotate entry point" action, four times round to the file's own entry location
    for (int i = 0; i <= SurveyComplexItem::EntryLocationLast; i++) {
        survey->rotateEntryPoint();
    }
    QCOMPARE(plan->missionController()->readyForSaveState(), int(VisualMissionItem::ReadyForSave));
    QObject referenceParent;
    const QList<MissionItem*> reference =
        acceptanceWithoutCameraMode(tagGridPlanMissionItems(plan.get(), &referenceParent));

    // The tag grid's side: one item, laid out from the same values
    const std::unique_ptr<PlanMasterController> gridPlan = tagGridOfflinePlan(params.origin);
    TagGridItem* const item = tagGridInsertItem(gridPlan.get(), params.origin);
    QVERIFY(item);
    item->setTerrainQuery([](const QList<QGeoCoordinate>&, auto) {});
    item->createGrid(params);
    QVERIFY2(item->gridError().isEmpty(), qPrintable(item->gridError()));
    QCOMPARE(gridPlan->missionController()->readyForSaveState(), int(VisualMissionItem::ReadyForSave));
    QCOMPARE(item->laneCount(), expected.value(QStringLiteral("laneCount")).toInt());
    if (!TagGridPath::lanesAlong(params)) {
        QCOMPARE(TagGridPath::LEAD_IN_AHEAD_M, expected.value(QStringLiteral("leadInAheadM")).toDouble());
        QCOMPARE(TagGridPath::LEAD_OUT_BACK_M, expected.value(QStringLiteral("leadOutBackM")).toDouble());
    }
    QObject builtParent;
    const QList<MissionItem*> built = tagGridPlanMissionItems(gridPlan.get(), &builtParent);

    // The same mission, item for item
    QCOMPARE(built.count(), reference.count());
    for (qsizetype i = 0; i < built.count(); i++) {
        const MissionItem* want = reference[i];
        const MissionItem* got = built[i];
        const QString where = QStringLiteral("item %1, command %2").arg(i).arg(want->command());
        QVERIFY2(got->sequenceNumber() == int(i), qPrintable(where));
        QVERIFY2(got->command() == want->command(), qPrintable(where));
        QVERIFY2(got->frame() == want->frame(), qPrintable(where));
        QVERIFY2(got->autoContinue() == want->autoContinue(), qPrintable(where));
        QVERIFY2(acceptanceSameParam(got->param1(), want->param1()), qPrintable(where + QStringLiteral(" param1")));
        QVERIFY2(acceptanceSameParam(got->param2(), want->param2()), qPrintable(where + QStringLiteral(" param2")));
        QVERIFY2(acceptanceSameParam(got->param3(), want->param3()), qPrintable(where + QStringLiteral(" param3")));
        QVERIFY2(acceptanceSameParam(got->param4(), want->param4()), qPrintable(where + QStringLiteral(" param4")));
        const bool global = (want->frame() == MAV_FRAME_GLOBAL) || (want->frame() == MAV_FRAME_GLOBAL_RELATIVE_ALT);
        if (global) {
            QVERIFY2(std::abs(got->param5() - want->param5()) < ACCEPTANCE_LATLON_TOLERANCE_DEG,
                     qPrintable(
                         where +
                         QStringLiteral(" lat %1 vs %2").arg(got->param5(), 0, 'f', 9).arg(want->param5(), 0, 'f', 9)));
            QVERIFY2(std::abs(got->param6() - want->param6()) < ACCEPTANCE_LATLON_TOLERANCE_DEG,
                     qPrintable(
                         where +
                         QStringLiteral(" lon %1 vs %2").arg(got->param6(), 0, 'f', 9).arg(want->param6(), 0, 'f', 9)));
        } else {
            QVERIFY2(acceptanceSameParam(got->param5(), want->param5()), qPrintable(where + QStringLiteral(" param5")));
            QVERIFY2(acceptanceSameParam(got->param6(), want->param6()), qPrintable(where + QStringLiteral(" param6")));
        }
        QVERIFY2(acceptanceSameParam(got->param7(), want->param7()),
                 qPrintable(where + QStringLiteral(" alt %1 vs %2").arg(got->param7()).arg(want->param7())));
    }
}

void AutoGridAcceptanceTest::_defaultsMatchFlownSurvey()
{
    // Michael's hand-made Plan-view survey, flown as run a1 in SITL (phase 2b). Its polygon was hand-drawn, so only
    // the options are compared: a grid made from the defaults flies with the same ones.
    const std::unique_ptr<PlanMasterController> plan =
        acceptanceLoadPlan(acceptanceRefDir + QStringLiteral("a1_phase2b.plan"));
    SurveyComplexItem* const a1 = acceptanceSurvey(plan.get());
    QVERIFY2(a1, "a1 has no survey");
    MissionSettingsItem* const a1Settings = plan->missionController()->visualItems()->value<MissionSettingsItem*>(0);
    QVERIFY(a1Settings);

    TagGridPath::Params params;
    params.origin = QGeoCoordinate(47.3977, 8.5456);
    params.altitudeM = 30.0;
    params.laneDirection = TagGridPath::LaneDirection::Across;
    const std::unique_ptr<PlanMasterController> gridPlan = tagGridOfflinePlan(params.origin);
    TagGridItem* const grid = tagGridInsertItem(gridPlan.get(), params.origin);
    QVERIFY(grid);
    grid->setTerrainQuery([](const QList<QGeoCoordinate>&, auto) {});
    grid->createGrid(params);
    QVERIFY2(grid->gridError().isEmpty(), qPrintable(grid->gridError()));
    MissionSettingsItem* const gridSettings =
        gridPlan->missionController()->visualItems()->value<MissionSettingsItem*>(0);
    QVERIFY(gridSettings);

    QCOMPARE(a1->flyAlternateTransects()->rawValue().toBool(), params.alternateTransects);
    QCOMPARE(a1->cameraCalc()->adjustedFootprintSide()->rawValue().toDouble(), params.spacingM);
    for (TransectStyleComplexItem* transects : std::initializer_list<TransectStyleComplexItem*>{a1, grid}) {
        QCOMPARE(transects->turnAroundDistance()->rawValue().toDouble(), 15.0);
        QCOMPARE(transects->hoverAndCapture()->rawValue().toBool(), false);
        QCOMPARE(transects->refly90Degrees()->rawValue().toBool(), false);
        QVERIFY(transects->cameraCalc()->isManualCamera());
        QCOMPARE(transects->cameraCalc()->adjustedFootprintFrontal()->rawValue().toDouble(), 0.0);
        QCOMPARE(transects->cameraCalc()->distanceToSurface()->rawValue().toDouble(), 30.0);
        QCOMPARE(transects->cameraCalc()->distanceMode(), QGroundControlQmlGlobal::AltitudeFrameRelative);
    }
    for (MissionSettingsItem* settings : {a1Settings, gridSettings}) {
        QVERIFY(settings->speedSection()->specifyFlightSpeed());
        QCOMPARE(settings->speedSection()->flightSpeed()->rawValue().toDouble(), 6.0);
    }
}

UT_REGISTER_TEST(AutoGridAcceptanceTest, TestLabel::Unit)
