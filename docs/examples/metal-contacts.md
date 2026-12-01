# Metal contacts

This detector recipe separates three copper-coloured contacts from the textured grey background in the current 640 × 480 USB camera scene. It uses HSV colour separation, blur and morphological closing to connect the silver middle to the coloured ends. Small regions are filtered out.

In **Object Detector**, select the camera, then **Recipe → Load detector recipe…** and choose `metal-contacts.recipe.json`. Resume live capture and verify one box around each complete contact. **Objects** shows positions and track IDs. Save the workspace to retain the settings. Loading a detector recipe preserves the camera source and calibration.

The recipe uses hue 0–45, saturation 40–255, value 100–255, blur 5, Close with kernel 11, and area 500–4000 px². These are starting values for this scene; retune for different lighting, backgrounds or image sizes. Touching parts may merge. The angle is the long axis, with a 180° ambiguity. Robot picking still requires valid camera-to-robot calibration.
