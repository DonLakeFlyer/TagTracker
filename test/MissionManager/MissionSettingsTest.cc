#include "MissionSettingsTest.h"

#include "MissionSettingsItem.h"
#include "PlanMasterController.h"
#include "Vehicle.h"

#include <QtTest/QSignalSpy>

void MissionSettingsTest::init()
{
    VisualMissionItemTest::init();
    _settingsItem = new MissionSettingsItem(planController(), false /* flyView */);
}

void MissionSettingsTest::cleanup()
{
    delete _settingsItem;
    VisualMissionItemTest::cleanup();
}

void MissionSettingsTest::_testCameraSectionDirty()
{
    CameraSection* cameraSection = _settingsItem->cameraSection();
    QVERIFY(!cameraSection->dirty());
    QVERIFY(!_settingsItem->dirty());
    // Dirtying the camera section should also dirty the item
    cameraSection->setDirty(true);
    QVERIFY(_settingsItem->dirty());
    // Clearing the dirty bit from the item should also clear the dirty bit on the camera section
    _settingsItem->setDirty(false);
    QVERIFY(!cameraSection->dirty());
}

void MissionSettingsTest::_testSpeedSectionDirty()
{
    SpeedSection* speedSection = _settingsItem->speedSection();
    QVERIFY(!speedSection->dirty());
    QVERIFY(!_settingsItem->dirty());
    // Dirtying the speed section should also dirty the item
    speedSection->setDirty(true);
    QVERIFY(_settingsItem->dirty());
    // Clearing the dirty bit from the item should also clear the dirty bit on the camera section
    _settingsItem->setDirty(false);
    QVERIFY(!speedSection->dirty());
}

void MissionSettingsTest::_testPlanHomeFollowsUnderwayVehicle()
{
    Vehicle* const vehicle = planController()->managerVehicle();
    QGeoCoordinate vehicleHome(47.3977, 8.5456, 488.0);

    // A vehicle on the ground leaves the planned home for the user to set
    vehicle->_setHomePosition(vehicleHome);
    QVERIFY(!_settingsItem->homePositionFromVehicle());
    QVERIFY(!_settingsItem->coordinate().isValid());

    QSignalSpy fromVehicleSpy(_settingsItem, &MissionSettingsItem::homePositionFromVehicleChanged);
    vehicle->_setUnderway(true);
    QVERIFY(_settingsItem->homePositionFromVehicle());
    QCOMPARE(fromVehicleSpy.count(), 1);
    QCOMPARE(_settingsItem->coordinate(), vehicleHome);
    QCOMPARE(_settingsItem->plannedHomePositionAltitude()->rawValue().toDouble(), 488.0);

    // The terrain height under home doesn't replace the vehicle's own home altitude
    QVERIFY(QMetaObject::invokeMethod(_settingsItem, "_setHomeAltFromTerrain", Q_ARG(double, 100.0)));
    QCOMPARE(_settingsItem->coordinate().altitude(), 488.0);

    vehicleHome = QGeoCoordinate(47.3990, 8.5470, 495.0);
    vehicle->_setHomePosition(vehicleHome);
    QCOMPARE(_settingsItem->coordinate(), vehicleHome);

    // After landing the planned home stays where it was and is the user's to move again
    vehicle->_setUnderway(false);
    QVERIFY(!_settingsItem->homePositionFromVehicle());
    QCOMPARE(_settingsItem->coordinate(), vehicleHome);
}

#include "UnitTest.h"

UT_REGISTER_TEST(MissionSettingsTest, TestLabel::Unit, TestLabel::MissionManager)
