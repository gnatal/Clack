#!/usr/bin/env bash
# Sets up a Clack server on a fresh Linux VPS, or upgrades one it set up.
#
#   curl -fsSLO https://github.com/gnatal/Clack/releases/latest/download/install-vps.sh
#   sudo bash install-vps.sh
#
# It asks for what it needs. Every answer also has an option:
#   --mode docker|systemd   Docker + Caddy (default), or systemd + static binary
#   --domain <host>         public name clients connect to, e.g. chat.example.com
#   --name <workspace>      workspace name shown in the app
#   --tls-cert <pem> --tls-key <pem>   systemd mode: use this certificate
#   --no-tls                no TLS (metadata travels in clear; for tests or a proxy)
#   --no-backups            do not enable the daily backup
#   --version <x.y.z>       release to install (default: the newest)
#   --tarball <file>        use a downloaded clack-server-*.tar.gz instead
#   --yes                   ask nothing. Accepts Let's Encrypt's terms of service
#                           (https://letsencrypt.org/repository/) for --domain
#
# Run again to upgrade: the configuration and data are kept. Replaced unit and
# compose files are kept once as *.bak; put changes in a systemd drop-in or in
# docker-compose.override.yml, which upgrades never touch.
set -euo pipefail

readonly REPO_URL="https://github.com/gnatal/Clack"
readonly DOCKER_DIR=/opt/clack
readonly CONFIG=/etc/clack/clack-server.toml
readonly TLS_DROPIN=/etc/systemd/system/clack-server.service.d/tls.conf
readonly HEALTH_URL=http://127.0.0.1:9200/healthz
readonly CHAT_PORT=7200

mode="" domain="" workspace="" version="" tarball="" tls_cert="" tls_key=""
use_tls=1 use_backups=1 assume_yes=0 is_upgrade=0
work=""

say() { printf '\n\033[1m%s\033[0m\n' "$*"; }
warn() { printf 'warning: %s\n' "$*" >&2; }
die() { printf 'error: %s\n' "$*" >&2; exit 1; }
has() { command -v "$1" > /dev/null 2>&1; }

usage() { sed -n '2,/^set -/{/^set -/d;s/^# \{0,1\}//;p;}' "$0"; }

ask() {  # <question> <default>: prints the answer
    local answer=""
    if [ "${assume_yes}" = 1 ]; then
        printf '%s' "$2"
        return
    fi
    read -r -p "$1${2:+ [$2]}: " answer < /dev/tty || die "no terminal to ask on: use the options (--help)"
    printf '%s' "${answer:-$2}"
}

confirm() {  # <question>: default yes
    local answer
    answer="$(ask "$1 (y/n)" y)"
    [[ "${answer}" =~ ^[Yy] ]]
}

parse_args() {
    while [ $# -gt 0 ]; do
        case "$1" in
            --no-tls) use_tls=0 ;;
            --no-backups) use_backups=0 ;;
            --yes) assume_yes=1 ;;
            -h | --help) usage; exit 0 ;;
            --mode | --domain | --name | --version | --tarball | --tls-cert | --tls-key)
                [ $# -ge 2 ] || die "$1 needs a value"
                case "$1" in
                    --mode) mode="$2" ;;
                    --domain) domain="$2" ;;
                    --name) workspace="$2" ;;
                    --version) version="${2#v}" ;;
                    --tarball) tarball="$2" ;;
                    --tls-cert) tls_cert="$2" ;;
                    --tls-key) tls_key="$2" ;;
                esac
                shift
                ;;
            *) die "unknown option $1 (see --help)" ;;
        esac
        shift
    done
}

# --- Checks and questions ----------------------------------------------------

check_host() {
    [ "$(uname -s)" = Linux ] || die "this script sets up Linux servers"
    [ "$(id -u)" -eq 0 ] || die "run it as root: sudo bash $0"
    case "$(uname -m)" in
        x86_64) arch=x86_64 ;;
        aarch64 | arm64) arch=arm64 ;;
        *) die "no server build for $(uname -m): only x86_64 and arm64" ;;
    esac
    local tool
    for tool in curl tar sha256sum awk; do
        has "${tool}" || die "${tool} is missing: install it first"
    done
}

choose_mode() {
    if [ -z "${mode}" ] && [ -f "${DOCKER_DIR}/.env" ]; then
        mode=docker
    elif [ -z "${mode}" ] && [ -f "${CONFIG}" ]; then
        mode=systemd
    elif [ -z "${mode}" ]; then
        echo "1) Docker + Caddy (recommended): container, automatic certificate"
        echo "2) systemd + prebuilt binary: no Docker, certificate from certbot"
        mode="$(ask "Install with" 1)"
    fi
    case "${mode}" in
        1 | docker) mode=docker ;;
        2 | systemd) mode=systemd ;;
        *) die "choose docker or systemd" ;;
    esac
    if [ "${mode}" = systemd ]; then
        [ -d /run/systemd/system ] || die "this machine does not run systemd"
        [ ! -f "${CONFIG}" ] || is_upgrade=1
    elif [ -f "${DOCKER_DIR}/.env" ]; then
        is_upgrade=1
    fi
}

is_domain() { [[ "$1" =~ ^([a-z0-9]([a-z0-9-]{0,61}[a-z0-9])?\.)+[a-z][a-z0-9-]*[a-z0-9]$ && ${#1} -le 253 ]]; }

is_address() { [[ "$1" =~ ^[0-9]{1,3}(\.[0-9]{1,3}){3}$ || ("$1" =~ ^[0-9a-fA-F:]+$ && "$1" == *:*:*) ]]; }

choose_settings() {
    [ -n "${domain}" ] || domain="$(ask "Domain name of this server (e.g. chat.example.com)" "")"
    domain="${domain,,}"
    if ! is_domain "${domain}"; then
        [ "${use_tls}" = 0 ] || die "'${domain}' is not a domain name, and a certificate needs one (or use --no-tls)"
        is_address "${domain}" || die "'${domain}' is neither a domain name nor an IP address"
    fi
    [ -n "${workspace}" ] || workspace="$(ask "Workspace name" Clack)"
    # The name goes into .env and TOML: leave out what either would interpret.
    if [[ "${workspace}" =~ [\'\"\\\$\`[:cntrl:]] || "${workspace}" =~ ^\ |\ $ || -z "${workspace}" ]]; then
        die "the workspace name cannot be empty, start or end with a space, or contain ' \" \\ \$ or \`"
    fi
    if [ -n "${tls_cert}${tls_key}" ]; then
        [ "${mode}" = systemd ] || die "--tls-cert and --tls-key are for --mode systemd"
        [ "${use_tls}" = 1 ] || die "--no-tls and --tls-cert exclude each other"
        [ -r "${tls_cert}" ] && [ -r "${tls_key}" ] || die "--tls-cert and --tls-key must both name readable files"
        tls_cert="$(realpath "${tls_cert}")"
        tls_key="$(realpath "${tls_key}")"
        [[ ! "${tls_cert}${tls_key}" =~ [[:space:]%:] ]] || die "certificate paths cannot contain spaces, % or :"
    fi
}

needs_acme() { [ "${use_tls}" = 1 ] && [ -z "${tls_cert}" ]; }

explain_network() {
    say "Firewall"
    echo "Clack needs these ports. With ufw:"
    echo "    ufw allow ${CHAT_PORT}/tcp    # chat"
    echo "    ufw allow ${CHAT_PORT}/udp    # calls"
    if needs_acme; then
        echo "    ufw allow 80/tcp      # Let's Encrypt certificate"
        [ "${mode}" != docker ] || echo "    ufw allow 443/tcp     # Caddy"
    fi
    echo "Open the same ports in your provider's firewall, if it has one."
    needs_acme || return 0
    if ! getent ahosts "${domain}" > /dev/null; then
        warn "${domain} does not resolve yet: add an A (and AAAA) record for this server"
    fi
    confirm "Does ${domain} point here, and are the ports open?" || die "run this script again when they are"
}

# --- Release files -------------------------------------------------------------

fetch_release() {
    if [ -z "${tarball}" ]; then
        if [ -z "${version}" ]; then
            local latest
            latest="$(curl -fsSL -o /dev/null -w '%{url_effective}' "${REPO_URL}/releases/latest")" \
                || die "could not reach ${REPO_URL}/releases"
            version="${latest##*/v}"
        fi
        [[ "${version}" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || die "no published release found (or bad --version)"
        local name="clack-server-${version}-linux-${arch}.tar.gz"
        local base="${REPO_URL}/releases/download/v${version}"
        say "Downloading ${name}"
        tarball="${work}/${name}"
        curl -fSL --progress-bar -o "${tarball}" "${base}/${name}" || die "release v${version} has no ${name}"
        curl -fsSL -o "${work}/SHA256SUMS" "${base}/SHA256SUMS" || die "release v${version} has no SHA256SUMS"
        (cd "${work}" && awk -v f="${name}" '$2 == f || $2 == "*" f' SHA256SUMS > sum && [ -s sum ] \
            && sha256sum -c --quiet sum) || die "checksum mismatch: do not use this download"
    fi
    mkdir "${work}/release"
    tar -C "${work}/release" --strip-components=1 --no-same-owner -xzf "${tarball}" || die "cannot unpack ${tarball}"
    # Not run from here: /tmp is often mounted noexec.
    [ -f "${work}/release/clack_server" ] || die "${tarball} is not a clack-server release"
}

# --- Docker + Caddy ----------------------------------------------------------

require_docker() {
    if ! has docker; then
        confirm "Docker is not installed. Install it now with Docker's script (https://get.docker.com)?" \
            || die "install Docker, then run this script again"
        curl -fsSL -o "${work}/get-docker.sh" https://get.docker.com
        sh "${work}/get-docker.sh"
    fi
    docker info > /dev/null 2>&1 || die "Docker is installed but not running"
    docker compose version > /dev/null 2>&1 || die "the Docker Compose plugin is missing (docker-compose-plugin)"
}

compose() { (cd "${DOCKER_DIR}" && docker compose "$@"); }

write_env() {
    local certs="/certs/caddy/certificates/acme-v02.api.letsencrypt.org-directory/${domain}/${domain}"
    {
        echo "# Written by install-vps.sh. All settings: .env.example"
        echo "CLACK_WORKSPACE_NAME='${workspace}'"
        echo "CLACK_REGISTRATION=invite_only"
        [ -z "${CLACK_IMAGE:-}" ] || echo "CLACK_IMAGE=${CLACK_IMAGE}"
        if [ "${use_tls}" = 1 ]; then
            echo "COMPOSE_PROFILES=caddy"
            echo "CLACK_DOMAIN=${domain}"
            echo "CLACK_TLS_CERT=${certs}.crt"
            echo "CLACK_TLS_KEY=${certs}.key"
        fi
    } > "${DOCKER_DIR}/.env"
}

write_docker_backup_units() {
    cat > /etc/systemd/system/clack-backup.service <<UNIT
# Written by install-vps.sh: a daily verified backup into the Docker volume
# clack_clack_backups. Copy the backups to another machine as well.
[Unit]
Description=Back up the Clack chat server
After=docker.service

[Service]
Type=oneshot
WorkingDirectory=${DOCKER_DIR}
ExecStart=$(command -v docker) compose exec -T clack clack-backup
UNIT
    install -m644 "${work}/release/deploy/clack-backup.timer" /etc/systemd/system/
}

install_docker() {
    require_docker
    install -d -m755 "${DOCKER_DIR}"
    local deploy="${work}/release/deploy"
    install -b -S .bak -m644 -t "${DOCKER_DIR}" "${deploy}/docker-compose.yml" "${deploy}/Caddyfile" "${deploy}/.env.example"
    cp -R "${deploy}/monitoring" "${DOCKER_DIR}/"
    [ "${is_upgrade}" = 1 ] || write_env
    say "Starting the containers"
    compose pull || warn "could not pull every image; using local ones"
    compose up -d
    if [ "${use_backups}" = 1 ] && [ -d /run/systemd/system ]; then
        write_docker_backup_units
    fi
}

# --- systemd + static binary ---------------------------------------------------

obtain_certificate() {
    if ! has certbot; then
        say "Installing certbot"
        if has apt-get; then
            apt-get update -qq && DEBIAN_FRONTEND=noninteractive apt-get install -y -qq certbot
        elif has dnf; then
            dnf install -y -q certbot
        else
            die "install certbot, then run this script again (or use --tls-cert)"
        fi
    fi
    confirm "Accept Let's Encrypt's terms of service (https://letsencrypt.org/repository/)?" \
        || die "no certificate without them (use --tls-cert or --no-tls)"
    certbot certonly --standalone --non-interactive --agree-tos --register-unsafely-without-email -d "${domain}" \
        || die "Let's Encrypt refused: check that ${domain} points here and that port 80 is open"
    tls_cert="/etc/letsencrypt/live/${domain}/fullchain.pem"
    tls_key="/etc/letsencrypt/live/${domain}/privkey.pem"
    # systemd copies credentials at start, so a renewed certificate needs one.
    install -d -m755 /etc/letsencrypt/renewal-hooks/deploy
    printf '#!/bin/sh\nsystemctl try-restart clack-server.service\n' > /etc/letsencrypt/renewal-hooks/deploy/clack-server.sh
    chmod 755 /etc/letsencrypt/renewal-hooks/deploy/clack-server.sh
}

write_tls_dropin() {
    install -d -m755 "$(dirname "${TLS_DROPIN}")"
    cat > "${TLS_DROPIN}" <<UNIT
# Written by install-vps.sh: hands the certificate to the server only.
[Service]
LoadCredential=tls.crt:${tls_cert}
LoadCredential=tls.key:${tls_key}
UNIT
}

write_config() {
    install -d -m755 /etc/clack
    NAME="${workspace}" TLS="${use_tls}" awk '
        BEGIN { creds = "/run/credentials/clack-server.service/" }
        /^name = / { print "name = \"" ENVIRON["NAME"] "\""; next }
        ENVIRON["TLS"] == 1 && /^# cert = / { print "cert = \"" creds "tls.crt\""; next }
        ENVIRON["TLS"] == 1 && /^# key = / { print "key = \"" creds "tls.key\""; next }
        { print }
    ' "${work}/release/deploy/clack-server.toml.example" > "${work}/clack-server.toml"
    install -m644 "${work}/clack-server.toml" "${CONFIG}"
}

install_systemd() {
    local release="${work}/release"
    if [ "${is_upgrade}" = 0 ]; then
        ! needs_acme || obtain_certificate
        [ "${use_tls}" = 0 ] || write_tls_dropin
        write_config
    fi
    install -Dm755 -t /usr/local/bin "${release}/clack_server" "${release}/clack_export"
    /usr/local/bin/clack_server --version || die "the server binary does not run on this machine"
    install -Dm755 "${release}/deploy/clack-backup.sh" /usr/local/lib/clack/clack-backup.sh
    install -Dm644 "${release}/self_hosting.md" /usr/share/doc/clack/self_hosting.md
    install -b -S .bak -m644 -t /etc/systemd/system "${release}"/deploy/clack-{server,backup}.service \
        "${release}/deploy/clack-backup.timer"
    say "Starting clack-server"
    systemctl daemon-reload
    systemctl enable --quiet clack-server.service
    systemctl restart clack-server.service
}

# --- Result --------------------------------------------------------------------

is_healthy() {
    if [ "${mode}" = docker ]; then
        compose exec -T clack wget -q -T 4 -O /dev/null "${HEALTH_URL}" 2> /dev/null
    else
        curl -fsS -m 4 -o /dev/null "${HEALTH_URL}" 2> /dev/null
    fi
}

server_logs() {
    if [ "${mode}" = docker ]; then
        compose logs --no-color --no-log-prefix clack
    else
        journalctl -u clack-server --no-pager -o cat
    fi
}

wait_until_healthy() {
    say "Waiting for the server"
    local limit=30
    # With Caddy the server restarts until the first certificate exists.
    [ "${mode}" != docker ] || [ "${use_tls}" = 0 ] || limit=180
    local deadline=$((SECONDS + limit))
    until is_healthy; do
        if [ "${SECONDS}" -ge "${deadline}" ]; then
            server_logs | tail -n 20 >&2
            [ "${mode}" != docker ] || [ "${use_tls}" = 0 ] || compose logs --tail 20 caddy >&2
            die "the server is not healthy after ${limit} seconds; its last log lines are above"
        fi
        sleep 2
    done
    echo "healthy"
}

print_invite() {
    local code host="${domain}" query=""
    # The code is alone on its line; Docker may put log lines around it.
    code="$(server_logs | grep -Eo '^ +[A-Z0-9]{5}(-[A-Z0-9]{5}){3}$' | tail -n 1 | tr -d ' ' || true)"
    [[ "${host}" != *:* ]] || host="[${host}]"
    [ "${use_tls}" = 0 ] || query="?tls=1"
    if [ -z "${code}" ]; then
        warn "no first invite in the log: this database already has one or more accounts"
        return
    fi
    say "Your workspace is ready"
    echo "Open Clack and paste this into the server field. It creates the first account,"
    echo "works once, and expires in 7 days:"
    printf '\n    clack://invite/%s:%s/%s%s\n' "${host}" "${CHAT_PORT}" "${code}" "${query}"
}

print_operations() {
    say "Day to day"
    if [ "${mode}" = docker ]; then
        echo "    cd ${DOCKER_DIR}"
        echo "    docker compose exec clack clack_server --create-invite --expires 7d --max-uses 1"
        echo "    docker compose logs -f clack"
        echo "    docker compose pull && docker compose up -d    # upgrade"
    else
        echo "    journalctl -u clack-server -f"
        echo "    systemctl reload clack-server                  # after editing ${CONFIG}"
        echo "    sudo bash install-vps.sh                       # upgrade"
    fi
    echo "Guide: ${REPO_URL}/blob/main/documentation/self_hosting.md"
}

main() {
    parse_args "$@"
    check_host
    choose_mode
    work="$(mktemp -d)"
    trap 'rm -rf "${work}"' EXIT
    if [ "${is_upgrade}" = 1 ]; then
        say "Upgrading the existing ${mode} installation (configuration and data are kept)"
    else
        choose_settings
        explain_network
    fi
    fetch_release
    "install_${mode}"
    wait_until_healthy
    if [ "${use_backups}" = 1 ] && [ -f /etc/systemd/system/clack-backup.timer ] && [ "${is_upgrade}" = 0 ]; then
        systemctl daemon-reload
        systemctl enable --now --quiet clack-backup.timer
        echo "daily backups: on (systemctl list-timers clack-backup.timer)"
    fi
    if [ "${is_upgrade}" = 1 ]; then
        say "Upgrade finished"
    else
        print_invite
    fi
    print_operations
}

main "$@"
