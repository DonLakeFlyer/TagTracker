### Tag Grid

Tag Tracker adds a **Tag Grid** template to the **Plan** view for searching with an omni antenna. Use it
once you know roughly where the tag is, to locate it more exactly with a small grid of closely spaced lanes.

It creates an ordinary mission, so you check it on the map, upload it and start it like any other plan. It has no
takeoff item: it is created and started while the drone is already flying, and the plan's home position is taken
from the drone.

The plan is meant to be created, uploaded and flown in one go. A saved plan reloads as plain waypoints: it flies the
same path, but the grid and its editor are gone, and each waypoint is changed on its own.

### Creating the Plan

1. Fly to where you think the tag is and point the drone towards it.
1. Open the **Plan** view and select **Tag Grid**. The drone must be flying.
1. The grid is created ahead of the drone, from its position, heading and altitude at that moment. Check it on the
   map and adjust the values in the editor if needed. Each change redraws the grid:
    - **Lanes** - along the drone's heading (the default) or across it. Along the heading lets you point the drone
      along the contours of a slope, so the lanes don't climb and descend.
    - **Width**, **Depth** and **Lane spacing** - the size of the grid. The width or depth is adjusted to a whole
      number of lanes.
    - **Speed** and **Start side**.
    - **Terrain following** and **Height above ground** - fly at a height above the terrain instead of at the
      drone's current altitude. It starts off. It can be turned on once the terrain heights for the grid are in
      ("Getting terrain heights…"): from the terrain tiles already downloaded, or from the elevation server when
      online. Without them the unchecked box is greyed out, with "No terrain data for this grid". If terrain data
      becomes unavailable after it is turned on, it stays on and the plan cannot be uploaded or saved until the data
      is available again, or you turn it off yourself. The height starts as the drone's real height above the ground
      at the grid's origin, its altitude above sea level minus the terrain there. Above 120 m it shows red with a
      reminder to check the legal ceiling, but it can still be flown.
1. Upload the plan, return to the **Fly** view and start the mission.

The drone flies the lanes, returns to the point the grid was created from and holds there.

The map and terrain profile show the outbound leg from the drone's position when the grid was created. If the drone
moves before the mission starts, the actual outbound leg will start from its new position.

If the editor shows a message in place of the lane count, the grid can't be flown with the current values and the
plan can't be uploaded. Change the values until the message goes away.

Under the summary the editor shows the **Lowest clearance** over the terrain along the whole flight path, the legs
from and back to the grid's origin included. The leg from the origin counts only where it is lower than the drone's
own height above the ground when the grid was created, so hovering low doesn't set it off. Below 20 m it shows red:
check the path. Without terrain data and with terrain following off, it shows, in orange, the altitude above sea
level the whole path must clear terrain at. Both are warnings only: the plan can still be uploaded.

Change the grid by its values in the editor. The whole grid is one item in the plan, so its area can't be dragged on
the map and its waypoints can't be edited or deleted one at a time.

The values each new grid starts with are in the **Tag Grid** settings.

### Vehicle Setup

These PX4 parameters give gentle turns and keep the drone on its lanes. Tag Tracker does not set them.

| Parameter | Value | Why |
| --- | --- | --- |
| `MPC_ACC_HOR` | 1.5 (default 3) | Gentler turns at the end of each lane |
| `NAV_ACC_RAD` | 5 (default 10) | At 10 the drone cuts the turnaround corners and enters each lane 3 to 4 m off its row |

### Testing in PX4 SITL

PX4's default Gazebo world puts the Zurich start position at sea level, while the real terrain there is at about
488 m. Tag Grid takes the plan's home altitude from the drone, so in that world the plan is drawn far below the
terrain and a terrain following grid would send the simulated drone climbing about 488 m. Start SITL with the home
position set, all three values together:

```bash
PX4_HOME_LAT=47.397971 PX4_HOME_LON=8.546164 PX4_HOME_ALT=488 make px4_sitl gz_x500
```
