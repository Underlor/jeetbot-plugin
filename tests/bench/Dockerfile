# Bench image: an official OBS Studio .deb, Xvfb, PulseAudio with null sinks as monitoring devices, obs-websocket
# (shipped in the .deb) and the Python the tests need. Build context: tests/bench. Built by run.sh with the versions
# pinned in versions.sh.
ARG UBUNTU=24.04
# The crash report preloaded into OBS (crashstack.c), built against the libc of the image it runs in.
FROM ubuntu:${UBUNTU} AS crashstack
COPY apt-install.sh /usr/local/bin/
RUN apt-install.sh gcc libc6-dev && rm -rf /var/lib/apt/lists/*
COPY crashstack.c /src/
RUN gcc -shared -fPIC -O2 -g -Wall -o /libcrashstack.so /src/crashstack.c

FROM ubuntu:${UBUNTU}
ARG OBS_DEB_URL
ARG OBS_DEB_SHA256
ENV DEBIAN_FRONTEND=noninteractive
# apt-install.sh retries a failed apt-get install (a mirror out of sync); Dockerfile.build and run.sh's ASan image use it
COPY apt-install.sh /usr/local/bin/
RUN apt-install.sh \
    ca-certificates curl xvfb xauth xdotool dbus-x11 fonts-dejavu-core fonts-noto-color-emoji \
    libgl1-mesa-dri libglx-mesa0 libegl1 libgbm1 mesa-vulkan-drivers \
    pulseaudio pulseaudio-utils ffmpeg sox procps gdb libcap2-bin \
    python3 python3-pip python3-numpy python3-pytest \
 && pip3 install --break-system-packages obsws-python==1.8.1 \
 && curl -fsSL -o /tmp/obs.deb "$OBS_DEB_URL" \
 && echo "$OBS_DEB_SHA256  /tmp/obs.deb" | sha256sum -c - \
 && apt-install.sh /tmp/obs.deb \
 && rm -rf /var/lib/apt/lists/* /tmp/obs.deb \
 # gdb attaches as the non-root user obs: where kernel.yama.ptrace_scope is 1 (hosted runners) that takes the capability
 # in the file, on top of `--cap-add SYS_PTRACE` in run.sh
 && setcap cap_sys_ptrace+eip "$(readlink -f /usr/bin/gdb)"
# the fake «JeetBot» server (fake_link_server.py), at the versions of the real one; its own layer keeps the big one above
RUN pip3 install --break-system-packages python-socketio==5.16.3 uvicorn==0.39.0 websockets==15.0.1
# ubuntu:26.04 ships a default user "ubuntu" that may own uid 1000; create obs with whatever uid is free
RUN useradd -m -s /bin/bash -G audio obs
COPY assets /opt/bench-assets
COPY config /opt/bench-config
COPY mkprofile.sh entry.sh select_collection.py /opt/bench/
COPY --from=crashstack /libcrashstack.so /opt/bench/
RUN python3 /opt/bench-assets/gen_signals.py /opt/bench-assets && chown -R obs:obs /opt/bench-assets
# the certificate of the fake «JeetBot» server (on localhost) and, in the system's store, the test authority that signed it
COPY certificates.py /opt/bench/
RUN python3 /opt/bench/certificates.py /opt/bench/tls \
 && cp /opt/bench/tls/ca.pem /usr/local/share/ca-certificates/bench-test-authority.crt \
 && update-ca-certificates \
 && chown -R obs:obs /opt/bench/tls
USER obs
ENV HOME=/home/obs DISPLAY=:99 LIBGL_ALWAYS_SOFTWARE=1 QT_QPA_PLATFORM=xcb XDG_RUNTIME_DIR=/tmp/xdg
CMD ["/bin/bash", "/opt/bench/entry.sh"]
