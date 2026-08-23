# Android 4.4 LVGL demo

这是一个面向 Android 4.4（API 19）的纯 NativeActivity LVGL 移植骨架。Android 提供窗口、生命周期和触摸事件，LVGL 负责全部界面绘制；显示层把 LVGL 的 RGB565 软件帧缓冲提交到 `ANativeWindow`。

## 固定版本

- Android `minSdk 19`
- NDK `25.2.9519653`（r25c，最后一代支持 KitKat 的 NDK）
- CMake `3.22.1`
- LVGL `8.3.11`
- ABI `armeabi-v7a`

## 构建与运行

```powershell
$env:JAVA_HOME = "$env:USERPROFILE\scoop\apps\openjdk17\current"
./gradlew.bat assembleDebug
adb install -r app/build/outputs/apk/debug/app-debug.apk
adb shell am start -n com.example.lvglkitkat/android.app.NativeActivity
```

查看移植层日志：

```powershell
adb logcat -s LVGL-KitKat:I *:S
```

应用启动后运行 LVGL 官方 widgets demo，支持单点触摸。
