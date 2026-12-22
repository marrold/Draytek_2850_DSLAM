# Builder image for the Vigor 2850 OpenWrt build (CI).  Contains the build
# dependencies and the OpenWrt tree at the pinned commit with feeds installed
# and the host tools + toolchain already built, so an image build in CI only
# compiles the kernel, packages and image.  Built by
# .github/workflows/builder.yml; used by .github/workflows/build.yml.
#
#   docker build -f .github/builder/Dockerfile --build-arg OPENWRT_REF=<sha> .
#
# No proprietary firmware: built with PUBLIC=1; dl/ keeps only the host-tool
# and toolchain sources.
FROM ubuntu:24.04

ARG OPENWRT_REPO=https://github.com/openwrt/openwrt.git
ARG OPENWRT_REF=7591ac628475a6e0cd37601a8b6d12d335ff6818

ENV DEBIAN_FRONTEND=noninteractive FORCE_UNSAFE_CONFIGURE=1

RUN apt-get update -q && apt-get install -yq --no-install-recommends \
        build-essential clang flex bison g++ gawk gcc-multilib g++-multilib \
        gettext git libncurses-dev libssl-dev python3 python3-setuptools \
        python3-dev rsync swig unzip zlib1g-dev file wget ca-certificates \
        curl xz-utils zstd bzip2 patch perl time \
    && rm -rf /var/lib/apt/lists/*

# our tree, only to drive build.sh; removed afterwards
COPY openwrt /src/openwrt

# Clone + feeds, then give every file a whole-second mtime.  OpenWrt names its
# build stamps after an md5 of the source files' paths and mtimes (find_md5,
# %T@), and image layers keep mtimes to the second only: without this, every
# stamp is invalid in the container and the toolchain is rebuilt from scratch.
RUN WORK=/work V=/src/openwrt OPENWRT_REPO="$OPENWRT_REPO" OPENWRT_REF="$OPENWRT_REF" \
        SKIP_DEPS=1 STAGE=clone bash /src/openwrt/build.sh \
    && t=$(( $(date +%s) - 60 )) && find /work/openwrt -exec touch -h -d "@$t" {} +

RUN WORK=/work V=/src/openwrt SKIP_DEPS=1 PUBLIC=1 STAGE=toolchain \
        bash /src/openwrt/build.sh \
    && cd /work/openwrt \
    && rm -rf /src tmp logs \
    && echo "$OPENWRT_REF" > /work/openwrt/.builder-ref

WORKDIR /work/openwrt
