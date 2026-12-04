#include "AutoGridEditorUITest.h"

#include <cmath>

#include <QtCore/QRegularExpression>
#include <QtCore/QScopeGuard>
#include <QtQuick/QQuickItem>
#include <QtTest/QTest>

#include "AutoGridPreview.h"
#include "CustomPlugin.h"
#include "CustomSettings.h"
#include "Fact.h"
#include "MissionItem.h"
#include "MissionManager.h"
#include "MockLink.h"
#include "SettingsManager.h"
#include "UnitsSettings.h"
#include "Vehicle.h"

UT_REGISTER_TEST(AutoGridEditorUITest, TestLabel::Integration)

namespace {

CustomPlugin* editorTestPlugin()
{
    return qobject_cast<CustomPlugin*>(CustomPlugin::instance());
}

}  // namespace

void AutoGridEditorUITest::_openEditor(Vehicle* vehicle)
{
    // The airborne transition creates QGCPressure, which warns on hosts without a pressure backend
    ignoreLogMessage("Utilities.QGCSensors", QtWarningMsg, QRegularExpression(QStringLiteral("[Pp]ressure")));
    vehicle->sendMavCommand(vehicle->defaultComponentId(), MAV_CMD_NAV_TAKEOFF, false /* showError */, 0.0f, 0.0f, 0.0f,
                            0.0f, 0.0f, 0.0f, 30.0f /* altitude */);
    QVERIFY_TRUE_WAIT(vehicle->airborne(), TestTimeout::longMs());
    // Grids need at least AutoGridSurvey::MIN_GRID_ALTITUDE_M
    QVERIFY_TRUE_WAIT(vehicle->altitudeRelative()->rawValue().toDouble() > 15.0, TestTimeout::longMs());

    QVERIFY(clickButton(QStringLiteral("flyViewToolStrip_gridButton")));
    QVERIFY(verifyVisibility(QStringLiteral("autoGridEditorPanel"), true, QStringLiteral("after tapping Grid")));
}

void AutoGridEditorUITest::_editAndConfirm()
{
    CustomSettings* settings = editorTestPlugin()->customSettings();
    Fact* const modeFact = settings->detectionFlightMode();
    const QVariant savedMode = modeFact->rawValue();
    const auto restoreMode = qScopeGuard([modeFact, savedMode] { modeFact->setRawValue(savedMode); });
    modeFact->setRawValue(CustomSettings::SurveyDetection);
    // D 90 isn't a whole number of 20 m lanes: the editor snaps it, and the setting stays
    Fact* const depthFact = settings->gridDepth();
    Fact* const spacingFact = settings->gridLaneSpacing();
    const QVariant savedDepth = depthFact->rawValue();
    const QVariant savedSpacing = spacingFact->rawValue();
    const auto restoreCell = qScopeGuard([=] {
        depthFact->setRawValue(savedDepth);
        spacingFact->setRawValue(savedSpacing);
    });
    depthFact->setRawValue(90.0);
    spacingFact->setRawValue(20.0);
    // The card follows the app's units: feet for distances and heights, m/s for speed (so the mph reference shows)
    UnitsSettings* const units = SettingsManager::instance()->unitsSettings();
    const QList<Fact*> unitsFacts{units->horizontalDistanceUnits(), units->verticalDistanceUnits(),
                                  units->speedUnits()};
    QVariantList savedUnits;
    for (Fact* const fact : unitsFacts) {
        savedUnits.append(fact->rawValue());
    }
    const auto restoreUnits = qScopeGuard([&unitsFacts, &savedUnits] {
        for (qsizetype i = 0; i < unitsFacts.count(); i++) {
            unitsFacts[i]->setRawValue(savedUnits[i]);
        }
    });
    unitsFacts[0]->setRawValue(UnitsSettings::HorizontalDistanceUnitsFeet);
    unitsFacts[1]->setRawValue(UnitsSettings::VerticalDistanceUnitsFeet);
    unitsFacts[2]->setRawValue(UnitsSettings::SpeedUnitsMetersPerSecond);

    runWithMockLink(
        [] { return MockLink::startPX4MockLink(); },
        [this, settings](QPointer<MockLink>, Vehicle* vehicle) {
            AutoGridPreview* preview = editorTestPlugin()->gridPreview();
            _openEditor(vehicle);
            if (QTest::currentTestFailed()) {
                return;
            }
            QVERIFY(preview->editing());
            QVERIFY(!preview->path().isEmpty());
            // In feet: 90 m = 295 ft, 100 m = 328 ft, 125 m = 410 ft
            const auto lanesText = [preview](int distanceFt) {
                return QStringLiteral("%1 ft (%2 lanes)").arg(distanceFt).arg(preview->laneCount());
            };

            // Change 9: lanes along the heading by default. Survey's lane count is shown with the width, which the
            // lanes span, and the depth is the lane length, not snapped to lanes.
            QVERIFY(preview->lanesAlong());
            QCOMPARE(preview->laneCount(), 6);
            QVERIFY(verifyText(QStringLiteral("autoGridWidthValue"), lanesText(328), QStringLiteral("along: width")));
            QVERIFY(verifyText(QStringLiteral("autoGridDepthValue"), QStringLiteral("295 ft"),
                               QStringLiteral("along: depth 90 m, the lane length")));

            // Across: Survey's own lane count is shown with the depth, snapped to whole lanes
            QVERIFY(clickButton(QStringLiteral("autoGridLanesAcross")));
            QVERIFY(!preview->lanesAlong());
            const auto depthText = lanesText;
            QVERIFY(preview->laneCount() > 0);
            QVERIFY(verifyText(QStringLiteral("autoGridDepthValue"), depthText(328),
                               QStringLiteral("D 90 snapped to whole 20 m lanes")));
            QVERIFY(verifyText(QStringLiteral("autoGridSpacingValue"), QStringLiteral("66 ft"),
                               QStringLiteral("20 m spacing in feet")));

            // Spacing 20 → 25 m keeps 100 m; Depth + adds one spacing. The steps stay metric.
            QVERIFY(clickButton(QStringLiteral("autoGridSpacingPlus")));
            QCOMPARE(preview->spacing(), 25.0);
            QVERIFY(verifyText(QStringLiteral("autoGridSpacingValue"), QStringLiteral("82 ft"),
                               QStringLiteral("25 m spacing in feet")));
            QVERIFY(verifyText(QStringLiteral("autoGridDepthValue"), depthText(328),
                               QStringLiteral("after Lane spacing +")));
            QVERIFY(clickButton(QStringLiteral("autoGridDepthPlus")));
            QCOMPARE(preview->depth(), 125.0);
            QVERIFY(verifyText(QStringLiteral("autoGridDepthValue"), depthText(410), QStringLiteral("after Depth +")));
            QCOMPARE(settings->gridDepth()->rawValue().toDouble(), 90.0);

            // The panel's buttons edit this grid only
            const double width = settings->gridWidth()->rawValue().toDouble();
            QVERIFY(clickButton(QStringLiteral("autoGridWidthPlus")));
            QCOMPARE(preview->width(), width + AutoGridPreview::WIDTH_STEP_M);
            QCOMPARE(settings->gridWidth()->rawValue().toDouble(), width);
            QVERIFY(verifyText(QStringLiteral("autoGridWidthValue"),
                               AutoGridPreview::horizontalDistanceText(width + AutoGridPreview::WIDTH_STEP_M),
                               QStringLiteral("width in feet")));
            QVERIFY(preview->widthText().endsWith(QStringLiteral(" ft")));
            QVERIFY(verifyText(QStringLiteral("autoGridSummaryLabel"), preview->confirmMessage(),
                               QStringLiteral("summary after Width +")));
            QVERIFY2(preview->summary().contains(QStringLiteral("410 ft, 82 ft lanes, ~")),
                     qPrintable(preview->summary()));
            QVERIFY2(preview->summary().endsWith(QStringLiteral(" ft")), qPrintable(preview->summary()));
            QVERIFY(verifyEnabled(QStringLiteral("autoGridStartButton"), true, QStringLiteral("valid grid")));

            // Speed for this grid only, from the settings value, into the summary
            const double speed = settings->gridCruiseSpeed()->rawValue().toDouble();
            // In the app's speed unit, with the mph reference: e.g. "6.0 m/s (13 mph)"
            QVERIFY(verifyText(QStringLiteral("autoGridSpeedValue"),
                               QStringLiteral("%1 m/s (%2 mph)")
                                   .arg(QString::number(speed, 'f', 1))
                                   .arg(std::round(speed * 3600.0 / 1609.344)),
                               QStringLiteral("speed from the settings")));
            QVERIFY(clickButton(QStringLiteral("autoGridSpeedPlus")));
            QCOMPARE(preview->speed(), speed + 1.0);
            QCOMPARE(settings->gridCruiseSpeed()->rawValue().toDouble(), speed);
            QVERIFY(verifyText(QStringLiteral("autoGridSummaryLabel"), preview->confirmMessage(),
                               QStringLiteral("summary after Speed +")));

            // Terrain following: offered once QGC's terrain query (the test tiles) answers, off by default
            QVERIFY_TRUE_WAIT(preview->terrainAvailable(), TestTimeout::longMs());
            QVERIFY(
                verifyEnabled(QStringLiteral("autoGridTerrainCheckBox"), true, QStringLiteral("terrain available")));
            QVERIFY(!preview->terrainFollow());
            QVERIFY(verifyVisibility(QStringLiteral("autoGridHeightValue"), false, QStringLiteral("terrain off")));
            // Change 9: QGC's profile and the lowest clearance are shown with terrain following off too
            QVERIFY(verifyVisibility(QStringLiteral("autoGridTerrainProfile"), true, QStringLiteral("terrain off")));
            QVERIFY_TRUE_WAIT(!preview->clearanceText().isEmpty(), TestTimeout::longMs());
            QVERIFY(preview->clearanceText().startsWith(QStringLiteral("Lowest clearance ")));
            QVERIFY(preview->clearanceText().contains(QStringLiteral(" ft")));
            QVERIFY(verifyText(QStringLiteral("autoGridClearanceLabel"), preview->clearanceText(),
                               QStringLiteral("clearance, terrain off")));
            QVERIFY(verifyVisibility(QStringLiteral("autoGridTerrainUnavailableLabel"), false,
                                     QStringLiteral("terrain data available")));
            QVERIFY(verifyEnabled(QStringLiteral("autoGridStartButton"), true, QStringLiteral("clearance shown")));
            QVERIFY(clickButton(QStringLiteral("autoGridTerrainCheckBox")));
            QVERIFY(preview->terrainFollow());
            QVERIFY_TRUE_WAIT(preview->valid(), TestTimeout::longMs());
            QVERIFY(preview->summary().endsWith(QStringLiteral("above terrain")));

            // Height above ground, filled in from the vehicle's height at the tap, and QGC's terrain profile
            QVERIFY(verifyVisibility(QStringLiteral("autoGridHeightValue"), true, QStringLiteral("terrain on")));
            const double height = preview->heightAboveGround();
            QVERIFY(std::isfinite(height));
            QVERIFY(verifyText(QStringLiteral("autoGridHeightValue"),
                               QStringLiteral("%1 ft").arg(std::round(height / 0.3048)),
                               QStringLiteral("height above ground in feet")));
            QVERIFY(clickButton(QStringLiteral("autoGridHeightPlus")));
            QCOMPARE(preview->heightAboveGround(), height + AutoGridPreview::HEIGHT_STEP_M);
            QVERIFY(verifyVisibility(QStringLiteral("autoGridTerrainProfile"), true, QStringLiteral("terrain on")));
            // The soft maximum warns only: the line shows exactly when the height is above 120 m, Start grid stays on
            QVERIFY(verifyVisibility(QStringLiteral("autoGridHeightWarning"), preview->heightAboveSoftMax(),
                                     QStringLiteral("height warning")));
            if (preview->heightAboveSoftMax()) {
                QVERIFY(verifyText(QStringLiteral("autoGridHeightWarning"),
                                   QStringLiteral("Above 394 ft (120 m): check the legal ceiling."),
                                   QStringLiteral("height warning in feet")));
                QVERIFY_TRUE_WAIT(preview->valid(), TestTimeout::longMs());
                QVERIFY(verifyEnabled(QStringLiteral("autoGridStartButton"), true, QStringLiteral("above 120 m")));
            }
            // An edit rebuilds the plan: the profile is recreated for it
            QVERIFY(clickButton(QStringLiteral("autoGridWidthMinus")));
            QVERIFY(verifyVisibility(QStringLiteral("autoGridTerrainProfile"), true, QStringLiteral("after Width -")));
            QVERIFY(clickButton(QStringLiteral("autoGridWidthPlus")));
            QVERIFY_TRUE_WAIT(preview->valid(), TestTimeout::longMs());

            QVERIFY_TRUE_WAIT(!preview->clearanceText().isEmpty(), TestTimeout::longMs());
            QVERIFY(verifyText(QStringLiteral("autoGridClearanceLabel"), preview->clearanceText(),
                               QStringLiteral("clearance, terrain on")));

            QVERIFY(clickButton(QStringLiteral("autoGridTerrainCheckBox")));
            QVERIFY(!preview->terrainFollow());
            QVERIFY(preview->valid());
            QVERIFY(verifyVisibility(QStringLiteral("autoGridTerrainProfile"), true, QStringLiteral("terrain off")));

            // Start grid: the panel closes and the confirm slider opens; the preview stays
            const QList<MissionItem*> previewed = preview->planItems();
            const auto deletePreviewed = qScopeGuard([&previewed] { qDeleteAll(previewed); });
            QVERIFY(clickButton(QStringLiteral("autoGridStartButton")));
            QVERIFY(verifyVisibility(QStringLiteral("autoGridEditorPanel"), false, QStringLiteral("after Start grid")));
            QVERIFY(preview->confirming());
            QQuickItem* const confirmButton =
                findVisibleItem(_rootItem, QStringLiteral("guidedActionConfirmButton"), 3000);
            QVERIFY2(confirmButton, "Confirm slider never opened");

            // Slide to confirm: the edited grid is uploaded and the preview hands over to QGC's mission drawing
            QVERIFY(QMetaObject::invokeMethod(confirmButton, "activated"));
            QVERIFY(editorTestPlugin()->gridInProgress());
            QVERIFY_TRUE_WAIT(!preview->active(), TestTimeout::longMs());
            // Everything but the home item, which PX4 doesn't take
            QCOMPARE(vehicle->missionManager()->missionItems().count(), previewed.count() - 1);

            emit vehicle->flightModeChanged(QStringLiteral("Position"));
            QVERIFY_TRUE_WAIT(!editorTestPlugin()->gridInProgress(), TestTimeout::longMs());
        });
}

void AutoGridEditorUITest::_cancelClears()
{
    Fact* const modeFact = editorTestPlugin()->customSettings()->detectionFlightMode();
    const QVariant savedMode = modeFact->rawValue();
    const auto restoreMode = qScopeGuard([modeFact, savedMode] { modeFact->setRawValue(savedMode); });
    modeFact->setRawValue(CustomSettings::SurveyDetection);

    runWithMockLink(
        [] { return MockLink::startPX4MockLink(); },
        [this](QPointer<MockLink> mockLink, Vehicle* vehicle) {
            AutoGridPreview* preview = editorTestPlugin()->gridPreview();
            _openEditor(vehicle);
            if (QTest::currentTestFailed()) {
                return;
            }
            mockLink->clearReceivedMavlinkMessageCounts();

            QVERIFY(clickButton(QStringLiteral("autoGridCancelButton")));
            QVERIFY(verifyVisibility(QStringLiteral("autoGridEditorPanel"), false, QStringLiteral("after Cancel")));
            QVERIFY(!preview->active());

            // Start grid then cancelling the slider also clears it
            QVERIFY(clickButton(QStringLiteral("flyViewToolStrip_gridButton")));
            QVERIFY(clickButton(QStringLiteral("autoGridStartButton")));
            QVERIFY(preview->confirming());
            // The slider's close button: GuidedActionConfirm > its row > the confirm button
            QQuickItem* const confirmButton =
                findVisibleItem(_rootItem, QStringLiteral("guidedActionConfirmButton"), 3000);
            QVERIFY(confirmButton && confirmButton->parentItem());
            QVERIFY(QMetaObject::invokeMethod(confirmButton->parentItem()->parentItem(), "confirmCancelled",
                                              Q_ARG(QVariant, QVariant())));
            QVERIFY_TRUE_WAIT(!preview->active(), TestTimeout::shortMs());

            QCOMPARE(mockLink->receivedMavlinkMessageCount(MAVLINK_MSG_ID_MISSION_COUNT), 0);
            QVERIFY(!editorTestPlugin()->gridInProgress());
        });
}
