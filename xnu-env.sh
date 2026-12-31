# Source this before building XNU on Linux.
XNU_ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
export XNU_ROOT
export XNU_HOST_OS=$(uname)
export XNU_SRC=${XNU_SRC:-$XNU_ROOT/xnu-src}
export XNUDEPS=$XNU_ROOT/deps

# Target cross-compiler (era-appropriate: matches Apple clang 13/14 used for macOS 12).
export XNU_CLANG=${XNU_CLANG:-$XNUDEPS/llvm14/bin/clang}

# Target: macOS Monterey (macOS 12.3), x86_64
export XNU_SDK_VERSION=12.3
export XNU_SDK_PATH=$XNUDEPS/sdk/MacOSX12.3.sdk
export XNU_PLATFORM_PATH=$XNUDEPS/sdk/Platforms/MacOSX.platform

export PATH=$XNUDEPS/host/bin:$PATH
