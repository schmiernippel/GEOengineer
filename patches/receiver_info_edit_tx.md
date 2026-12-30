# Integration into RogueMaster 420 (Receive → Edit Values & ID → Transmit)

This folder contains the complete encoder/TX extension for **all 29 protocols** from:
`RogueMaster/flipperzero-firmware-wPlugins/tree/420/applications/external/weather_station`

## Wiring the "Edit & Send" button directly into `receiver_info.c`:
1. Copy `helpers/ws_tx_encoder.h` and `helpers/ws_tx_encoder.c` into `helpers/`.
2. Copy `scenes/weather_station_scene_edit.c` and `scenes/weather_station_scene_tx.c` into `scenes/`.
3. `weather_station_scene_edit.c` automatically allocates and registers `TextInput` (`WsTxViewTextInput`) on demand when **OK** is pressed on `Temp`, `Humidity`, or `Sensor ID`, and frees it on exit if it allocated it. Optionally, you can pre-allocate it in `weather_station_app.c`:
   ```c
   app->text_input = text_input_alloc();
   view_dispatcher_add_view(
       app->view_dispatcher, WsTxViewTextInput, text_input_get_view(app->text_input));
   // On free:
   view_dispatcher_remove_view(app->view_dispatcher, WsTxViewTextInput);
   text_input_free(app->text_input);
   ```
4. Register both scenes in `scenes/weather_station_scene_config.h`:
   ```c
   ADD_SCENE(weather_station, edit, Edit)
   ADD_SCENE(weather_station, tx, Tx)
   ```
5. In `scenes/weather_station_scene_receiver_info.c`, on **OK** press, read the last received
   `FlipperFormat*` from `ws_history_get_raw_data()`, copy `app->packet.raw_hi/raw_lo` plus
   the measured values and sensor ID, and call `scene_manager_next_scene(app->scene_manager, WeatherStationSceneEdit)`.
6. `weather_station_10px.png` is bundled in the project root (original 96-byte icon from RogueMaster 420).
