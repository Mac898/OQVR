/* Dropbear compile-time options for the headset's SSH server (oqvr-ssh bundle).
 * Root logs in with a key, or with the password the user set: oqvr-ssh passes -s (no password logins) unless root's
 * shadow entry holds a SHA-512 crypt hash, and never -B (blank passwords). PAM, forwarding and file transfer are
 * compiled out, so no command-line flag can turn one back on. Host keys are never generated on the device. */
#define DROPBEAR_SVR_PASSWORD_AUTH 1
#define DROPBEAR_SVR_PAM_AUTH 0
#define DROPBEAR_SVR_PUBKEY_AUTH 1
#define DROPBEAR_SVR_PUBKEY_OPTIONS 1
#define DROPBEAR_PLUGIN 0

#define DROPBEAR_SVR_LOCALTCPFWD 0
#define DROPBEAR_SVR_REMOTETCPFWD 0
#define DROPBEAR_SVR_LOCALSTREAMFWD 0
#define DROPBEAR_SVR_REMOTESTREAMFWD 0
#define DROPBEAR_SVR_AGENTFWD 0
#define DROPBEAR_X11FWD 0
#define DROPBEAR_SFTPSERVER 0

/* ed25519 keys only (host and user). */
#define DROPBEAR_RSA 0
#define DROPBEAR_DSS 0
#define DROPBEAR_ECDSA 0
#define DROPBEAR_ED25519 1
#define DROPBEAR_SK_KEYS 0

/* Never create a host key (-R): the host key is made on the host and pinned there. */
#define DROPBEAR_DELAY_HOSTKEY 0

#define DO_MOTD 0
#define INETD_MODE 0
#define LOG_COMMANDS 0

/* Client side (dbclient is not built; dropbearkey is, for the host-side key tools only). */
#define DROPBEAR_CLI_LOCALTCPFWD 0
#define DROPBEAR_CLI_REMOTETCPFWD 0
#define DROPBEAR_CLI_AGENTFWD 0
#define DROPBEAR_CLI_PROXYCMD 0
#define DROPBEAR_CLI_NETCAT 0
#define DROPBEAR_USE_PASSWORD_ENV 0
