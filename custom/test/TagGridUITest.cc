#include "TagGridUITest.h"

#include <QtQuick/QQuickItem>
#include <QtQuick/QQuickWindow>
#include <QtTest/QTest>

#include "CameraCalc.h"
#include "MissionController.h"
#include "QmlObjectListModel.h"
#include "TagGridItem.h"
#include "TagGridPath.h"

namespace {

// Tall enough that the panel shows the mission list and the inspector together
constexpr int tagGridUiWindowHeight = 1400;

const QGeoCoordinate tagGridUiMapCenter(47.397742, 8.545594);

}  // namespace

void TagGridUITest::_openPlanViewWithHome()
{
    startUI();
    if (QTest::currentTestFailed()) {
        return;
    }

    QVERIFY2(clickToolSelectDropdownButton(QStringLiteral("toolbar_viewPlan")), "Failed to navigate to Plan view");
    QVERIFY2(findVisibleItem(_rootItem, QStringLiteral("mainView_plan"), 2000), "Plan view did not appear");
    QVERIFY(_window);
    _window->resize(_window->width(), tagGridUiWindowHeight);

    QQuickItem* const map = findVisibleItem(_rootItem, QStringLiteral("planView_map"));
    QVERIFY2(map, "planView_map not found");
    map->setProperty("zoomLevel", 15.0);
    QVERIFY2(waitForCondition(
                 [&] {
                     // The map re-centers on its settings binding while it first gets a size, so keep asking
                     map->setProperty("center", QVariant::fromValue(tagGridUiMapCenter));
                     const QGeoCoordinate center = map->property("center").value<QGeoCoordinate>();
                     return center.isValid() && (center.distanceTo(tagGridUiMapCenter) < 1.0);
                 },
                 3000),
             "Map did not settle on the requested center");

    QVERIFY2(clickItemFraction(QStringLiteral("planView_map"), 0.4, 0.5), "Failed to click planView_map");
    MissionController* const controller = _missionController();
    QVERIFY(controller);
    QVERIFY2(waitForCondition([&] { return controller->homePositionSet(); }, 2000), "Home was not set");
}

MissionController* TagGridUITest::_missionController()
{
    QQuickItem* const planView = findVisibleItem(_rootItem, QStringLiteral("mainView_plan"));
    if (!planView) {
        return nullptr;
    }
    return qobject_cast<MissionController*>(planView->property("_missionController").value<QObject*>());
}

QQuickItem* TagGridUITest::_inspectorEditor(VisualMissionItem* item)
{
    if (!clickButton(QStringLiteral("planPanel_missionRow_") + QString::number(item->sequenceNumber()))) {
        return nullptr;
    }
    QQuickItem* const editorLoader = findVisibleItem(_rootItem, QStringLiteral("planPanel_inspectorEditor"), 2000);
    if (!editorLoader) {
        return nullptr;
    }
    (void) waitForCondition([&] { return editorLoader->property("item").value<QQuickItem*>() != nullptr; }, 2000);
    return editorLoader->property("item").value<QQuickItem*>();
}

void TagGridUITest::_itemShowsGridEditor()
{
    _openPlanViewWithHome();
    if (QTest::currentTestFailed()) {
        return;
    }
    MissionController* const controller = _missionController();

    // The template itself needs a flying vehicle; the item it creates doesn't
    auto* const item =
        qobject_cast<TagGridItem*>(controller->insertComplexMissionItem(TagGridItem::itemName, tagGridUiMapCenter, -1));
    QVERIFY(item);
    TagGridPath::Params params;
    params.origin = tagGridUiMapCenter;
    params.headingDeg = 37.5;
    params.altitudeM = 30.0;
    params.altitudeAmslM = 30.0;
    item->createGrid(params);
    QVERIFY2(item->gridError().isEmpty(), qPrintable(item->gridError()));

    // Drawn on the map by its own visual, whose area can't be dragged: the grid changes only by its editor's values
    QQuickItem* mapVisual = nullptr;
    QVERIFY2(waitForCondition(
                 [&] {
                     mapVisual = findItem(_rootItem, QStringLiteral("tagGridMapVisual"));
                     return mapVisual != nullptr;
                 },
                 5000),
             "Tag grid map visual did not load");
    QVERIFY(!mapVisual->property("polygonInteractive").toBool());

    QQuickItem* const editor = _inspectorEditor(item);
    QVERIFY2(editor, "Tag grid editor did not load");
    QCOMPARE(editor->objectName(), QStringLiteral("tagGridEditor"));

    QQuickItem* const outboundLeg = findItem(_rootItem, QStringLiteral("tagGridOutboundLeg"));
    QVERIFY(outboundLeg);
    QVERIFY(outboundLeg->isVisible());
    const QVariantList mapPath = outboundLeg->property("path").toList();
    QCOMPARE(mapPath.count(), 2);
    QVERIFY(mapPath.first().value<QGeoCoordinate>().distanceTo(params.origin) < 0.01);
    QVERIFY(mapPath.last().value<QGeoCoordinate>().distanceTo(item->entryCoordinate()) < 0.01);

    // A new grid: terrain following off, in the box and in the grid, and no height field
    QQuickItem* const terrainBox = findVisibleItem(_rootItem, QStringLiteral("tagGridEditor_terrainFollow"));
    QVERIFY(terrainBox);
    QVERIFY(!terrainBox->property("checked").toBool());
    QCOMPARE(item->cameraCalc()->distanceMode(), QGroundControlQmlGlobal::AltitudeFrameRelative);
    verifyVisibility(QStringLiteral("tagGridEditor_heightAboveGround"), false, QStringLiteral("terrain following off"));

    // Offered once the terrain heights are in (the unit-test terrain is at 0 m here): ticked, the height shows
    QVERIFY2(waitForCondition([&] { return terrainBox->isEnabled(); }, 10000), "Terrain following not offered");
    verifyVisibility(QStringLiteral("tagGridEditor_clearance"), true, QStringLiteral("terrain heights known"));
    verifyVisibility(QStringLiteral("tagGridEditor_terrainUnavailable"), false,
                     QStringLiteral("terrain heights known"));
    item->terrainFollow()->setRawValue(true);
    QVERIFY(terrainBox->property("checked").toBool());
    QCOMPARE(item->cameraCalc()->distanceMode(), QGroundControlQmlGlobal::AltitudeFrameCalcAboveTerrain);
    verifyVisibility(QStringLiteral("tagGridEditor_heightAboveGround"), true, QStringLiteral("terrain following on"));
    verifyVisibility(QStringLiteral("tagGridEditor_heightWarning"), false, QStringLiteral("at 30 m"));
    item->heightAboveGround()->setRawValue(130.0);
    verifyVisibility(QStringLiteral("tagGridEditor_heightWarning"), true, QStringLiteral("above 120 m"));
    item->setTerrainQuery([](const QList<QGeoCoordinate>&, auto done) { done(false, {}); });
    item->heightAboveGround()->setRawValue(129.0);
    QVERIFY(terrainBox->property("checked").toBool());
    QVERIFY(terrainBox->isEnabled());
    verifyVisibility(QStringLiteral("tagGridEditor_terrainStatus"), true, QStringLiteral("terrain data unavailable"));
    QVERIFY(clickButton(QStringLiteral("tagGridEditor_terrainFollow")));
    QVERIFY(!terrainBox->property("checked").toBool());
    QVERIFY(!terrainBox->isEnabled());
    verifyVisibility(QStringLiteral("tagGridEditor_heightAboveGround"), false, QStringLiteral("terrain following off"));
    verifyVisibility(QStringLiteral("tagGridEditor_summary"), true, QStringLiteral("valid grid"));
    verifyVisibility(QStringLiteral("tagGridEditor_error"), false, QStringLiteral("valid grid"));
    QQuickItem* const summary = findVisibleItem(_rootItem, QStringLiteral("tagGridEditor_summary"));
    QVERIFY(summary);
    QVERIFY2(summary->property("text").toString().startsWith(QStringLiteral("6 lanes")),
             qPrintable(summary->property("text").toString()));

    item->cruiseSpeed()->setRawValue(0.0);
    verifyVisibility(QStringLiteral("tagGridEditor_error"), true, QStringLiteral("invalid grid"));
    verifyVisibility(QStringLiteral("tagGridEditor_summary"), false, QStringLiteral("invalid grid"));
}

UT_REGISTER_TEST(TagGridUITest, TestLabel::Integration)
