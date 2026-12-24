GTIP — Drop-In glTF 2.0 Binary (.glb) Vehicle Models
=====================================================

Drop any standard uncompressed glTF 2.0 binary (.glb) 3D model into this folder
using one of the filenames below to replace GTIP's procedural vehicle mesh at
startup (with full embedded PBR baseColor + metallicRoughness texture decoding):

  Filename            Replaces          Auto-Fit Length   Default Wheels
  ----------------------------------------------------------------------
  sports_car.glb      Sports Car        4.60 m            Integrated (GLB)
  sedan.glb           Sedan             4.70 m            Integrated (GLB)
  muscle_car.glb      Muscle Car        4.80 m            Integrated (GLB)
  suv.glb             SUV               4.85 m            Integrated (GLB)
  pickup_truck.glb    Pickup Truck      5.50 m            Integrated (GLB)
  box_truck.glb       Box Truck         7.40 m            Integrated (GLB)
  police_car.glb      Police Cruiser    4.75 m            Integrated (GLB)
  speedboat.glb       Speedboat         6.60 m            N/A (Boat)
  patrol_boat.glb     Patrol Boat       7.80 m            N/A (Boat)

Compatible AI 3D Model Generators & Exporters:
  - Tripo3D (https://www.tripo3d.ai) -> Download as .glb
  - Meshy (https://www.meshy.ai) -> Export as .glb
  - Hunyuan3D 2.0 / 2.5 -> Export .glb with PBR textures
  - Rodin (Hyper3D) / TRELLIS -> Export .glb
  - Blender -> File -> Export -> glTF 2.0 (.glb), leave Draco Compression OFF

Auto-Normalization & Orientation:
  - GTIP automatically centers each .glb horizontally, places its lowest point
    on the road (y = 0), and uniformly scales it to the target vehicle length.
  - If a model was exported sideways along the X axis instead of +Z, GTIP
    automatically rotates it 90 degrees around Y.
  - If a model faces backwards (-Z instead of +Z), create a vehicles.cfg file
    in this folder (see vehicles.cfg.example) and set yaw_deg = 180.

Check gtip_runtime.log after launch to see loaded vertex/triangle counts and
embedded texture layers for every active .glb vehicle override.
