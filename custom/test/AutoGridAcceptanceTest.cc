#include "AutoGridAcceptanceTest.h"

#include <cmath>
#include <memory>

#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QScopeGuard>
#include <QtTest/QTest>

#include "AutoGridSurveyBuilder.h"
#include "CameraCalc.h"
#include "MissionController.h"
#include "MissionItem.h"
#include "MissionSettingsItem.h"
#include "PlanMasterController.h"
#include "QGCMapPolygon.h"
#include "QGroundControlQmlGlobal.h"
#include "QmlObjectListModel.h"
#include "SpeedSection.h"
#include "SurveyComplexItem.h"
#include "VisualMissionItem.h"

namespace {

const QString acceptanceRefDir = QStringLiteral(":/unittest/autogrid_ref/");
// 1e-7 degrees is ~1 cm, and MISSION_ITEM_INT's resolution
constexpr double ACCEPTANCE_LATLON_TOLERANCE_DEG = 1e-7;
// The generator's computed polygon shift (stored to 1 µm) against the builder's measured one, and the polygons' corners
constexpr double ACCEPTANCE_SHIFT_TOLERANCE_M = 1e-4;
constexpr double ACCEPTANCE_POLYGON_TOLERANCE_DEG = 1e-9;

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

/// MissionController's conversion for a send: every visual item's items, then the mission end action
QList<MissionItem*> acceptanceMissionItems(PlanMasterController* plan, QObject* parent)
{
    QList<MissionItem*> items;
    QmlObjectListModel* const visualItems = plan->missionController()->visualItems();
    int lastSequenceNumber = 0;
    for (int i = 0; i < visualItems->count(); i++) {
        VisualMissionItem* const visualItem = visualItems->value<VisualMissionItem*>(i);
        lastSequenceNumber = visualItem->lastSequenceNumber();
        visualItem->appendMissionItems(items, parent);
    }
    if (auto settingsItem = visualItems->value<MissionSettingsItem*>(0)) {
        (void) settingsItem->addMissionEndAction(items, lastSequenceNumber + 1, parent);
    }
    return items;
}

QJsonObject acceptanceExpected(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return QJsonObject();
    }
    return QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("autoGridExpected")).toObject();
}

AutoGridSurvey::Params acceptanceParams(const QJsonObject& expected)
{
    AutoGridSurvey::Params params;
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
                           ? AutoGridSurvey::StartSide::Right
                           : AutoGridSurvey::StartSide::Left;
    params.laneDirection = (expected[QStringLiteral("laneDirection")].toString() == QStringLiteral("Along"))
                               ? AutoGridSurvey::LaneDirection::Along
                               : AutoGridSurvey::LaneDirection::Across;
    return params;
}

bool acceptanceSameParam(double a, double b)
{
    return (std::isnan(a) && std::isnan(b)) || (a == b);
}

}  // namespace

void AutoGridAcceptanceTest::_matchesReferencePlan_data()
{
    QTest::addColumn<QString>("file");

    for (const char* name :
         {"psi000_left", "psi090_right", "psi225_left", "psi037.5_left_w120_d125_s25_v5", "psi300_right_no_alternate",
          "psi045_left_d080_lane_on_edge", "along_psi000_left", "along_psi142_right",
          "along_psi225_left_w140_d80_no_alternate", "along_psi300_right_w75_s25_v5"}) {
        QTest::newRow(name) << QStringLiteral("%1%2.plan").arg(acceptanceRefDir, QString::fromLatin1(name));
    }
}

void AutoGridAcceptanceTest::_matchesReferencePlan()
{
    QFETCH(QString, file);

    const QJsonObject expected = acceptanceExpected(file);
    QVERIFY2(!expected.isEmpty(), qPrintable(file));
    const AutoGridSurvey::Params params = acceptanceParams(expected);

    // QGC's side: the reference plan through File → Open's loader
    const std::unique_ptr<PlanMasterController> plan = acceptanceLoadPlan(file);
    SurveyComplexItem* const survey = acceptanceSurvey(plan.get());
    QVERIFY2(survey, "the reference plan has no survey");

    // The builder, for its polygon here and its mission below
    const AutoGridSurveyBuilder builder(params);
    QVERIFY2(builder.ready(), qPrintable(builder.error()));

    // The polygon written from the spec (§4, Change 1) and from Survey's sweep maths (Change 5) is the builder's: the
    // generator computes the shift, the builder measures it from Survey's lanes
    QVERIFY2(std::abs(builder.laneShiftM() - expected.value(QStringLiteral("polygonShiftM")).toDouble()) <
                 ACCEPTANCE_SHIFT_TOLERANCE_M,
             qPrintable(QStringLiteral("shift %1 vs %2")
                            .arg(builder.laneShiftM(), 0, 'f', 6)
                            .arg(expected.value(QStringLiteral("polygonShiftM")).toDouble(), 0, 'f', 6)));
    QCOMPARE(builder.extraWidthM(), expected.value(QStringLiteral("polygonExtraWidthM")).toDouble());
    // The lane count sets where the lead-out is (Change 7): the start side for an even count, the other for an odd one.
    // Along the heading (Change 9) it's always even.
    QCOMPARE(builder.laneCount(), expected.value(QStringLiteral("laneCount")).toInt());
    // The lead-in (Changes 6 and 7) and lead-out (Change 7) are compared with the rest of the mission below, from where
    // the file puts them. Along the heading the file has neither.
    if (!AutoGridSurvey::lanesAlong(params)) {
        QCOMPARE(AutoGridSurvey::LEAD_IN_AHEAD_M, expected.value(QStringLiteral("leadInAheadM")).toDouble());
        QCOMPARE(AutoGridSurvey::LEAD_OUT_BACK_M, expected.value(QStringLiteral("leadOutBackM")).toDouble());
    } else {
        QVERIFY(!expected.contains(QStringLiteral("leadInAheadM")));
        QVERIFY(!builder.leadInItem() && !builder.leadOutItem());
    }
    const QList<QGeoCoordinate> referencePolygon = survey->surveyAreaPolygon()->coordinateList();
    const QList<QGeoCoordinate> builderPolygon = builder.polygon();
    QCOMPARE(referencePolygon.count(), builderPolygon.count());
    for (qsizetype i = 0; i < referencePolygon.count(); i++) {
        QVERIFY2(std::abs(referencePolygon[i].latitude() - builderPolygon[i].latitude()) <
                         ACCEPTANCE_POLYGON_TOLERANCE_DEG &&
                     std::abs(referencePolygon[i].longitude() - builderPolygon[i].longitude()) <
                         ACCEPTANCE_POLYGON_TOLERANCE_DEG,
                 qPrintable(QStringLiteral("corner %1").arg(i)));
    }

    // A loaded survey flies the items stored in the file, and these files store none: regenerate them from the file's
    // options with the Plan view's "rotate entry point" action, four times round to the file's own entry location
    for (int i = 0; i <= SurveyComplexItem::EntryLocationLast; i++) {
        survey->rotateEntryPoint();
    }
    QCOMPARE(plan->missionController()->readyForSaveState(), int(VisualMissionItem::ReadyForSave));

    QObject referenceParent;
    const QList<MissionItem*> reference = acceptanceMissionItems(plan.get(), &referenceParent);

    // The builder's side
    const QList<MissionItem*> built = builder.planItems();
    const auto deleteBuilt = qScopeGuard([&built]() { qDeleteAll(built); });

    QCOMPARE(built.count(), reference.count());
    for (qsizetype i = 0; i < built.count(); i++) {
        const MissionItem* want = reference[i];
        const MissionItem* got = built[i];
        const QString where = QStringLiteral("item %1, command %2").arg(i).arg(want->command());
        QVERIFY2(got->sequenceNumber() == want->sequenceNumber(), qPrintable(where));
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

void AutoGridAcceptanceTest::_phase2bSurveyOptions()
{
    // Michael's hand-made Plan-view survey, flown as run a1 in SITL (phase 2b). Its polygon was hand-drawn, so only
    // the options are compared.
    const std::unique_ptr<PlanMasterController> plan =
        acceptanceLoadPlan(acceptanceRefDir + QStringLiteral("a1_phase2b.plan"));
    SurveyComplexItem* const a1 = acceptanceSurvey(plan.get());
    QVERIFY2(a1, "a1 has no survey");
    MissionSettingsItem* const a1Settings = plan->missionController()->visualItems()->value<MissionSettingsItem*>(0);
    QVERIFY(a1Settings);

    AutoGridSurvey::Params params;
    params.origin = QGeoCoordinate(47.3977, 8.5456);
    params.altitudeM = 30.0;
    params.laneDirection = AutoGridSurvey::LaneDirection::Across;
    const AutoGridSurveyBuilder builder(params);
    QVERIFY2(builder.ready(), qPrintable(builder.error()));
    SurveyComplexItem* const grid = builder.survey();
    MissionSettingsItem* const gridSettings =
        builder.planMasterController()->missionController()->visualItems()->value<MissionSettingsItem*>(0);

    for (SurveyComplexItem* survey : {a1, grid}) {
        QCOMPARE(survey->flyAlternateTransects()->rawValue().toBool(), true);
        QCOMPARE(survey->turnAroundDistance()->rawValue().toDouble(), 15.0);
        QCOMPARE(survey->hoverAndCapture()->rawValue().toBool(), false);
        QCOMPARE(survey->refly90Degrees()->rawValue().toBool(), false);
        QVERIFY(survey->cameraCalc()->isManualCamera());
        QCOMPARE(survey->cameraCalc()->adjustedFootprintSide()->rawValue().toDouble(), 20.0);
        QCOMPARE(survey->cameraCalc()->adjustedFootprintFrontal()->rawValue().toDouble(), 0.0);
        QCOMPARE(survey->cameraCalc()->distanceToSurface()->rawValue().toDouble(), 30.0);
        QCOMPARE(survey->cameraCalc()->distanceMode(), QGroundControlQmlGlobal::AltitudeFrameRelative);
    }
    for (MissionSettingsItem* settings : {a1Settings, gridSettings}) {
        QVERIFY(settings->speedSection()->specifyFlightSpeed());
        QCOMPARE(settings->speedSection()->flightSpeed()->rawValue().toDouble(), 6.0);
    }
}

UT_REGISTER_TEST(AutoGridAcceptanceTest, TestLabel::Unit)
