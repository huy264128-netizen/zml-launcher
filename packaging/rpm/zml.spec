Name:           zml
Version:        %{?zml_version}%{!?zml_version:0.0.0}
Release:        1%{?dist}
Summary:        Unofficial launcher for Minecraft Java Edition
License:        GPL-3.0-only AND MIT
URL:            https://github.com/huy264128-netizen/zml-launcher
Source0:        zml-source-v%{version}.tar.gz
ExclusiveArch:  x86_64

BuildRequires:  gcc-c++ >= 13
BuildRequires:  cmake >= 3.20
BuildRequires:  ninja-build
BuildRequires:  java-devel >= 17
BuildRequires:  qt6-qtbase-devel >= 6.9
BuildRequires:  qt6-qtnetworkauth-devel
BuildRequires:  qt6-qttools-devel
BuildRequires:  qt6-linguist
BuildRequires:  qtkeychain-qt6-devel
BuildRequires:  libarchive-devel
BuildRequires:  rust >= 1.89
BuildRequires:  cargo
BuildRequires:  python3
BuildRequires:  pkgconf-pkg-config
BuildRequires:  openssl-devel
BuildRequires:  libseccomp-devel
Requires:       bubblewrap
Requires:       xdg-dbus-proxy
Requires:       qt6-qtbase-gui >= 6.9
Requires:       ca-certificates
Requires:       libsecret
Requires:       openssl-libs
Requires:       dejavu-sans-fonts
Recommends:     aria2

%description
ZML manages Minecraft Java Edition instances, downloads and launch settings.

%prep
%setup -q -n zml

%build
%set_build_flags
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX=%{_prefix} -DZML_RELEASE_VERSION=%{version}
cmake --build build --parallel %{_smp_build_ncpus}
test "$(cat build/zml-version.txt)" = "%{version}"

%install
DESTDIR=%{buildroot} cmake --install build
install -Dm644 packaging/zml.desktop %{buildroot}%{_datadir}/applications/zml.desktop
install -Dm644 docs/Privacy.md %{buildroot}%{_docdir}/zml/Privacy.md

%files
%{_bindir}/zml
%{_bindir}/SandboxAgent.jar
%license %{_datadir}/zml/modrinth-sandbox
%{_datadir}/applications/zml.desktop
%{_datadir}/icons/hicolor/256x256/apps/zml.png
%dir %{_datadir}/zml
%license %{_datadir}/zml/LICENSE
%license %{_datadir}/zml/MaoTL-LICENSE
%doc %{_docdir}/zml
