# Part 22: RPM for Fedora / RHEL-like systems. Built by tools/package/rpm.sh,
# which stages prebuilt binaries in SOURCES (no %build step here).
Name:           clack
Version:        %{clack_version}
Release:        1%{?dist}
Summary:        Lightweight native chat client and hub server
License:        MIT
URL:            https://github.com/gnatal/Clack
# FFmpeg is loaded on first use; the rest comes from automatic ELF Requires.
Requires:       %{clack_ff_requires}
Recommends:     google-noto-sans-fonts, google-noto-color-emoji-fonts, libsecret, pipewire-libs, xdg-desktop-portal

%description
Native C11 chat client (SDL3) with end-to-end encryption, plus the
self-hosted clack_server hub.

%install
install -Dm755 %{_sourcedir}/clack %{buildroot}%{_bindir}/clack
install -Dm755 %{_sourcedir}/clack_server %{buildroot}%{_bindir}/clack_server
install -Dm644 %{_sourcedir}/clack.desktop %{buildroot}%{_datadir}/applications/clack.desktop
for px in 256 512; do
    install -Dm644 %{_sourcedir}/clack-${px}.png %{buildroot}%{_datadir}/icons/hicolor/${px}x${px}/apps/clack.png
done
mkdir -p %{buildroot}%{_datadir}/clack
cp -R %{_sourcedir}/locales %{buildroot}%{_datadir}/clack/locales
install -Dm644 %{_sourcedir}/LICENSE %{buildroot}%{_licensedir}/%{name}/LICENSE

%files
%{_bindir}/clack
%{_bindir}/clack_server
%{_datadir}/applications/clack.desktop
%{_datadir}/icons/hicolor/*/apps/clack.png
%{_datadir}/clack/locales
%license %{_licensedir}/%{name}/LICENSE
