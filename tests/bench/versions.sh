# OBS Studio versions of the bench images: official release .debs, checked against their sha256 in the Dockerfile.
# The 30.x image exists for the refusal test only (the plugin needs 31.1 or newer).
OBS_RELEASES=https://github.com/obsproject/obs-studio/releases/download
declare -A UBUNTU_OF=([31]=24.04 [32]=24.04 [33]=26.04 [30]=24.04)
declare -A OBS_VERSION_OF=([31]=31.1.2 [32]=32.2.2 [33]=33.0.3 [30]=30.2.3)
declare -A OBS_DEB_SHA256_OF=(
  [31]=95af3e3961b53c34c40fed5d68d3c6d14444ec592ded93a9c91b56cd5a376fae
  [32]=b6557ca2059287210332accc94c267094050489cffffc5c832e746e3a418dab0
  [33]=5056f517efafcf720047fb3848e5c04398ddbd9caea548f5e2024ed32c97689a
  [30]=9395f52a93ce6310bf0c96a97bc2180fb27df62c0ceb6b04bb14e07fd0008fb3
)
