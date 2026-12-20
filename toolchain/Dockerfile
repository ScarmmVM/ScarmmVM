# Cross toolchain for Acorn A3020 (ARM250 = ARMv2a, 26-bit, no halfword loads).
# GCC 7.3 is one of the last versions with -march=armv2a (removed in GCC 9).
FROM debian:buster
RUN echo 'deb http://archive.debian.org/debian buster main' > /etc/apt/sources.list \
 && apt-get -o Acquire::Check-Valid-Until=false update \
 && apt-get install -y --no-install-recommends gcc-arm-none-eabi binutils-arm-none-eabi make python3 \
 && rm -rf /var/lib/apt/lists/*
WORKDIR /src
