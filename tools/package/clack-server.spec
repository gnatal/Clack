# The server alone, as an RPM. Built by tools/package/server.sh from static
# binaries, so it has no library requirements and fits any RPM distribution.
%global debug_package %{nil}
%global __strip /bin/true
%global _build_id_links none
Name:           clack-server
Version:        %{clack_version}
Release:        1
Summary:        Self-hosted hub server for the Clack chat client
License:        MIT
URL:            https://github.com/gnatal/Clack
AutoReqProv:    no
Requires:       /bin/sh
Conflicts:      clack

%description
One static binary with TLS 1.3, SQLite storage and end-to-end encrypted
messages it cannot read. The clack package already contains the server.

%install
mkdir -p %{buildroot}
cp -R %{clack_tree}/. %{buildroot}/
install -Dm644 %{clack_root}/LICENSE %{buildroot}/usr/share/licenses/clack-server/LICENSE

%post -f %{clack_root}/tools/package/server-postinst.sh

%preun -f %{clack_root}/tools/package/server-prerm.sh

%files
%defattr(-,root,root)
/usr/bin/clack_server
/usr/bin/clack_export
%dir /usr/lib/clack
/usr/lib/clack/clack-backup.sh
/usr/lib/systemd/system/clack-server.service
/usr/lib/systemd/system/clack-backup.service
/usr/lib/systemd/system/clack-backup.timer
%dir /etc/clack
%config(noreplace) /etc/clack/clack-server.toml
%dir /usr/share/doc/clack
/usr/share/doc/clack/self_hosting.md
%dir /usr/share/licenses/clack-server
/usr/share/licenses/clack-server/LICENSE
