# Bench image: an official OBS Studio .deb, Xvfb, PulseAudio with null sinks as monitoring devices, obs-websocket
# (shipped in the .deb) and the Python the tests need. Build context: tests/bench. Built by run.sh with the versions
# pinned in versions.sh.
ARG UBUNTU=24.04
# The crash report preloaded into OBS (crashstack.c), built against the libc of the image it runs in.
FROM ubuntu:${UBUNTU} AS crashstack
RUN apt-get update && apt-get install -y --no-install-recommends gcc libc6-dev && rm -rf /var/lib/apt/lists/*
COPY crashstack.c /src/
RUN gcc -shared -fPIC -O2 -g -Wall -o /libcrashstack.so /src/crashstack.c

FROM ubuntu:${UBUNTU}
ARG OBS_DEB_URL
ARG OBS_DEB_SHA256
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
    ca-certificates curl xvfb xauth xdotool dbus-x11 fonts-dejavu-core fonts-noto-color-emoji \
    libgl1-mesa-dri libglx-mesa0 libegl1 libgbm1 mesa-vulkan-drivers \
    pulseaudio pulseaudio-utils ffmpeg sox procps gdb libcap2-bin \
    python3 python3-pip python3-numpy python3-pytest \
 && pip3 install --break-system-packages obsws-python==1.8.1 \
 && curl -fsSL -o /tmp/obs.deb "$OBS_DEB_URL" \
 && echo "$OBS_DEB_SHA256  /tmp/obs.deb" | sha256sum -c - \
 && apt-get install -y --no-install-recommends /tmp/obs.deb \
 && rm -rf /var/lib/apt/lists/* /tmp/obs.deb \
 # gdb attaches as the non-root user obs: where kernel.yama.ptrace_scope is 1 (hosted runners) that takes the capability
 # in the file, on top of `--cap-add SYS_PTRACE` in run.sh
 && setcap cap_sys_ptrace+eip "$(readlink -f /usr/bin/gdb)"
# ubuntu:26.04 ships a default user "ubuntu" that may own uid 1000; create obs with whatever uid is free
RUN useradd -m -s /bin/bash -G audio obs
COPY assets /opt/bench-assets
COPY config /opt/bench-config
COPY mkprofile.sh entry.sh select_collection.py /opt/bench/
COPY --from=crashstack /libcrashstack.so /opt/bench/
RUN python3 /opt/bench-assets/gen_signals.py /opt/bench-assets && chown -R obs:obs /opt/bench-assets
USER obs
ENV HOME=/home/obs DISPLAY=:99 LIBGL_ALWAYS_SOFTWARE=1 QT_QPA_PLATFORM=xcb XDG_RUNTIME_DIR=/tmp/xdg
CMD ["/bin/bash", "/opt/bench/entry.sh"]
