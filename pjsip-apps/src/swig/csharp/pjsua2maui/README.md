# pjsua2maui - pjsip on .net maui 

The app runs on Android, iOS, Mac Catalyst and Windows. It needs the .NET 10
SDK; the solution is `pjsua2maui.slnx`. Mac Catalyst and Windows support is
experimental.

## STEPS FOR BUILDING:

### Android

- SETUP:
    - Visual Studio Code & .NET MAUI - [Install steps](https://learn.microsoft.com/en-us/dotnet/maui/get-started/installation?view=net-maui-11.0&tabs=visual-studio-code)
    - Java 17 
    - Android NDK r21d or later
    - pjsip v2.14.1 or later

-  Run the following commands:

```bash 
    export ANDROID_SDK_ROOT=/somewhere/there/is/installed/the/sdk/
    sdkmanager --install "ndk;28.0.12674087" --channel=3 --sdk_root=$ANDROID_SDK_ROOT
    sdkmanager --install "cmake;3.31.0" --sdk_root=$ANDROID_SDK_ROOT
    sdkmanager --install "build-tools;35.0.0" "platform-tools" "platforms;android-36" --sdk_root=$ANDROID_SDK_ROOT
    echo yes | sdkmanager --licenses --sdk_root=$ANDROID_SDK_ROOT
```
note:
If you are sharing the Android SDK location with Android Studio, the recommended way to install/update the SDK and accept licenses is by using Android Studio.

- Create the following variable: 

```bash

export ANDROID_NDK_ROOT=/path/to/ndk/root/installation

```

- Then build pjsip

For device: 
```bash
    ./configure-android
```

For simulator:
```bash

TARGET_ABI=x86_64  ./configure-android
make dep && make clean && make

```


after run make dep and make, run the make on ``` pjsip-apps/src/swig/csharp ``` folder

```bash

make 

```

then start the android emulator, go to ``` pjsip-apps/src/swig/csharp/pjsua2maui/pjsua2maui ``` and run:

```bash

dotnet workload restore
dotnet restore
dotnet build -t:Run -c Debug -f net10.0-android  

```
or, for run in device:

Open Android Studio and connect an Android device, such as by using "Pair Devices Using Wifi"
(Optional) Start Logcat in VS Code, for obtaining Android log.
Install Logcat: View-Extensions. Install Logcat extension.
Start Logcat: View-Command Pallette.

### iOS

- SETUP:
    - Visual Studio Code & .NET MAUI - [Install steps](https://learn.microsoft.com/en-us/dotnet/maui/get-started/installation?view=net-maui-11.0&tabs=visual-studio-code)
    - Xcode 26 or later (needed by .NET 10)
    - pjsip v2.14.1 or later

- PREPARING:
 
- Building pj stack:

Create the following ``` config_site.h ```  :

```c 

#define PJ_CONFIG_IPHONE 1
#define PJMEDIA_HAS_VIDEO 1
#define PJMEDIA_HAS_VID_TOOLBOX_CODEC 1
 
#include <pj/config_site_sample.h>

```
Create the following variable:

```bash

export DEVPATH="`xcrun -sdk iphonesimulator --show-sdk-platform-path`/Developer"

```
Run configure with the following flags to build the lib to run on simulator:

```bash

MIN_IOS="-miphoneos-version-min=15.0" ARCH="-arch x86_64" CFLAGS="-O2 -m32 -mios-simulator-version-min=15.0 -fembed-bitcode" LDFLAGS="-O2 -m32 -mios-simulator-version-min=15.0 -fembed-bitcode" ./configure-iphone

```
For run on device: 

```bash
./configure-iphone
```

after run make dep and make, run the make on ``` pjsip-apps/src/swig/csharp ``` folder

```bash

make 

```

then go to ``` pjsip-apps/src/swig/csharp/pjsua2maui/pjsua2maui ``` and run:

For simulator:

```bash
dotnet workload restore
dotnet restore
dotnet build -t:Run -c Debug -f net10.0-ios -p:_DeviceName=:v2:udid=UDID_OF_YOUR_EMULATOR
```

For device:

```bash
dotnet workload restore
dotnet restore
dotnet build -t:Run -c Debug -f net10.0-ios -p:_DeviceName=:v2:udid=UDID_OF_YOUR_DEVICE
```

For the codesign, here are the steps:

```bash
dotnet publish -c Debug -f net10.0-ios -p:RuntimeIdentifier=ios-arm64
```
Open the resulting .ipa file in Xcode: ``` pjsip-apps/src/swig/csharp/pjsua2maui/pjsua2maui/bin/Debug/net10.0-ios/ios-arm64/publish/pjsua2maui.ipa ```

Drag it to your connected device under "Devices and Simulators."
Xcode will handle the signing and deployment.

### Mac Catalyst (experimental)

Use the same ``` config_site.h ``` as for iOS, and configure pjsip for Mac
Catalyst (on an Intel Mac, use `x86_64` instead of `arm64` in `ARCH` and in
the target):

```bash
SDK=`xcrun --sdk macosx --show-sdk-path`
DEVPATH="`xcrun --sdk macosx --show-sdk-platform-path`/Developer" \
IPHONESDK=$SDK ARCH="-arch arm64" \
MIN_IOS="-target arm64-apple-ios15.0-macabi -iframework $SDK/System/iOSSupport/System/Library/Frameworks -isystem $SDK/System/iOSSupport/usr/include" \
./configure-iphone
```

after running make, run the make on ``` pjsip-apps/src/swig/csharp ``` folder,
which puts the bindings in ``` Platforms/MacCatalyst ```.

then go to ``` pjsip-apps/src/swig/csharp/pjsua2maui/pjsua2maui ``` and run:

```bash
dotnet workload restore
dotnet restore
dotnet build -t:Run -c Debug -f net10.0-maccatalyst
```

### Windows (experimental)

Build the bindings with CMake (see below), with SWIG in the PATH:

```bat
cmake -B build-win -A x64 -DPJ_BUILD_SWIG_CSHARP=ON
cmake --build build-win --config Release
```

and copy them into the project:

```bat
xcopy /Y /I build-win\pjsip-apps\src\swig\csharp\cs\*.cs pjsip-apps\src\swig\csharp\pjsua2maui\pjsua2maui\Platforms\Windows\pjsua2\
xcopy /Y /I build-win\pjsip-apps\src\swig\csharp\lib\pjsua2.dll pjsip-apps\src\swig\csharp\pjsua2maui\pjsua2maui\Platforms\Windows\Native\x64\
```

then go to ``` pjsip-apps/src/swig/csharp/pjsua2maui/pjsua2maui ``` and run:

```bat
dotnet workload restore
dotnet restore
dotnet build -t:Run -c Debug -f net10.0-windows10.0.19041.0
```

For video, CMake also needs SDL2 and a video codec (libvpx or OpenH264) where
it can find them, e.g. installed with vcpkg and passed with
`-DCMAKE_PREFIX_PATH=<vcpkg>\installed\x64-windows`. The app then needs their
DLLs, such as `SDL2.dll`, next to it or in the `PATH`: without them the app
opens, but SIP doesn't start.

On Windows, the incoming video is shown in a window of its own rather than in
the call page.

### Building pjsip with CMake instead

CMake can replace the `configure-android`/`configure-iphone`, `make` and
`make` in `pjsip-apps/src/swig/csharp` steps above. With
`-DPJ_BUILD_SWIG_CSHARP=ON` it builds the bindings into
`<build>/pjsip-apps/src/swig/csharp` and copies them into this project, in
the same places (point `PJSUA2_MAUI_DIR` at another copy of the project, or
set it empty to skip the copy). It needs SWIG 4.0 or later. Configure once
per ABI or architecture.

Android, e.g. for the emulator:

```bash
cmake -B build-android-x86_64 \
  -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_ROOT/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=x86_64 -DANDROID_PLATFORM=android-23 \
  -DANDROID_STL=c++_shared -DPJ_BUILD_SWIG_CSHARP=ON
cmake --build build-android-x86_64 -j
```

iOS, for the Simulator on Apple silicon (`iphoneos` for a device):

```bash
cmake -B build-ios-sim -G Xcode -DCMAKE_SYSTEM_NAME=iOS \
  -DCMAKE_OSX_SYSROOT=iphonesimulator -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DPJ_BUILD_SWIG_CSHARP=ON
cmake --build build-ios-sim -j
```

Then build and run the app with `dotnet` as above.
