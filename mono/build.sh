#!/bin/bash
# build.sh <android-ndk-r10e> : builds libmono-o3.so, the Mono runtime of Unity 2017.4 with optimisation and the changes of broforce-vita.patch.
# Same compiler and settings as external/buildscripts/build_runtime_android.sh in Unity's sources, plus -O2. Needs git, autoconf, automake, libtool, make (Linux).
# WARNING: the loader hooks some functions of the runtime. Test any new build in the emulator before you use it.
set -e
N=$(cd "${1:?folder of android-ndk-r10e}" && pwd); H=$(cd "$(dirname "$0")" && pwd); W=$H/work; S=$W/mono; mkdir -p "$W"
if [ ! -d "$S/.git" ]; then
  git init -q "$S"; git -C "$S" remote add origin https://github.com/Unity-Technologies/mono.git
  git -C "$S" fetch -q --depth 1 origin 1895d46c0b092bf91d4fb15414dd5cc7b9d4d59a; git -C "$S" checkout -q FETCH_HEAD; git -C "$S" apply "$H/broforce-vita.patch"
fi
P=$N/platforms/android-9/arch-arm; T=$N/toolchains/arm-linux-androideabi-4.8/prebuilt/linux-x86_64/bin/arm-linux-androideabi-
F="-DANDROID -DPLATFORM_ANDROID -DLINUX -D__linux__ -DHAVE_USR_INCLUDE_MALLOC_H -DPAGE_SIZE=0x1000 -D_POSIX_PATH_MAX=256 -DS_IWRITE=S_IWUSR -DHAVE_PTHREAD_MUTEX_TIMEDLOCK -DBRO_VITA=1 \
-fpic -g -funwind-tables -ffunction-sections -fdata-sections -DARM_FPU_VFP=1 -march=armv7-a -mfloat-abi=softfp -mfpu=vfpv3-d16 -DHAVE_ARMV6=1 -O2 -marm -mtune=cortex-a9 -fno-strict-aliasing"
cd "$S"; [ -f configure ] || NOCONFIGURE=1 ./autogen.sh
[ -f config.status ] || ./configure --prefix=/broforce-vita/p --cache-file=android_cross.cache --host=arm-eabi-linux --disable-mcs-build --disable-parallel-mark --disable-shared-handles \
  --with-sigaltstack=no --with-tls=pthread --with-glib=embedded --enable-nls=no mono_cv_uscore=yes \
  CC="${T}gcc --sysroot=$P" CXX="${T}g++ --sysroot=$P" CPP="${T}cpp" CXXCPP="${T}cpp" CFLAGS="$F" CXXFLAGS="$F" CPPFLAGS="$F -I$P/usr/include" \
  LDFLAGS="-Wl,--gc-sections -Wl,-rpath-link=$P/usr/lib -Wl,--fix-cortex-a8 -ldl -lm -llog -lc" LD=${T}ld AR=${T}ar AS=${T}as RANLIB=${T}ranlib STRIP=${T}strip
for d in eglib libgc mono; do make -j"$(nproc)" -C $d; done
${T}strip --strip-unneeded -o "$W/libmono-o3.so" mono/mini/.libs/libmono.so; ls -l "$W/libmono-o3.so"
