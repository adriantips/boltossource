#include <stdint.h>
#include "commands.h"
#include "ssh.h"
#include "users.h"
#include "shell.h"
#include "fs.h"
#include "crypto.h"
#include "kprintf.h"
#include "string.h"
#include <stdio.h>

int cmd_sshd(int argc, char **argv) {
    uint16_t port = SSH_PORT;
    if (argc > 1) {
        if (!strcmp(argv[1], "key")) return cmd_sshkey(argc - 1, argv + 1);
        int v = atoi(argv[1]);
        if (v <= 0 || v > 65535) { kprintf("sshd: bad port '%s'\n", argv[1]); return 1; }
        port = (uint16_t)v;
    }

    if (port < 1024 && !users_is_root()) {
        kprintf("sshd: port %u is privileged -- run it under sudo\n", port);
        return 1;
    }
    return ssh_server_run(port) == 0 ? 0 : 1;
}

static int selftest(void) {
    uint8_t priv[32], pub[65], nonce[32], h[32], r[32], sg[32];
    crypto_rand_bytes(priv, 32);
    p256_clamp_priv(priv);
    p256_pub_from_priv(priv, pub);
    for (int i = 0; i < 32; i++) h[i] = (uint8_t)(i * 7 + 1);

    int pass = 0, fail = 0, refused = 0;
    for (int t = 0; t < 8; t++) {
        crypto_rand_bytes(nonce, 32);
        if (p256_ecdsa_sign(h, 32, priv, nonce, r, sg) != 0) { refused++; continue; }
        if (p256_ecdsa_verify(h, 32, pub, r, sg) == 0) pass++;
        else fail++;
    }
    kprintf("ecdsa p256 sign/verify: %d ok, %d bad, %d nonces refused\n",
            pass, fail, refused);
    return (fail || !pass) ? 1 : 0;
}

int cmd_sshkey(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "selftest")) return selftest();

    if (argc > 1 && !strcmp(argv[1], "known")) {
        char h[80], fp[80];
        int n = 0;
        for (int i = 0; ssh_known_hosts_list(i, h, sizeof h, fp, sizeof fp); i++) {
            kprintf("  %-24s %s\n", h, fp);
            n++;
        }
        if (!n) kprintf("no hosts remembered yet (%s)\n", SSH_KNOWN_HOSTS_PATH);
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "forget")) {
        if (ssh_known_hosts_forget(argv[2]) != 0) {
            kprintf("sshkey: '%s' is not in %s\n", argv[2], SSH_KNOWN_HOSTS_PATH);
            return 1;
        }
        kprintf("forgot the host key for '%s'\n", argv[2]);
        return 0;
    }

    if (ssh_hostkey_load() != 0) { kprintf("sshkey: no host key\n"); return 1; }
    char fp[80];
    ssh_hostkey_fingerprint(fp, sizeof fp);
    kprintf("host key: ecdsa-sha2-nistp256\n");
    kprintf("stored  : %s\n", SSH_HOSTKEY_PATH);
    kprintf("finger  : %s\n", fp);
    kprintf("\nThis is the fingerprint an ssh client shows on a first connection.\n"
            "If it does not match what you see there, do not type your password.\n");
    return 0;
}

int cmd_ssh(int argc, char **argv) {
    uint16_t port = SSH_PORT;
    const char *password = 0;
    int i = 1;

    for (; i < argc; i++) {
        if (!strcmp(argv[i], "-p") && i + 1 < argc) {
            int v = atoi(argv[++i]);
            if (v <= 0 || v > 65535) { kprintf("ssh: bad port '%s'\n", argv[i]); return 1; }
            port = (uint16_t)v;
        } else if (!strcmp(argv[i], "-w") && i + 1 < argc) {
            password = argv[++i];
        } else break;
    }
    if (i >= argc) {
        kprintf("usage: ssh [-p PORT] [-w PASSWORD] [USER@]HOST [COMMAND...]\n");
        return 1;
    }

    char user[USER_NAME_MAX], host[80];
    const char *at = strchr(argv[i], '@');
    if (at) {
        uint32_t n = (uint32_t)(at - argv[i]);
        if (n >= sizeof user) { kprintf("ssh: user name too long\n"); return 1; }
        memcpy(user, argv[i], n); user[n] = 0;
        strncpy(host, at + 1, sizeof host - 1); host[sizeof host - 1] = 0;
    } else {
        const char *me = users_current();
        if (!me || !me[0]) {
            kprintf("ssh: nobody is signed in; give a user as USER@HOST\n");
            return 1;
        }
        strncpy(user, me, sizeof user - 1); user[sizeof user - 1] = 0;
        strncpy(host, argv[i], sizeof host - 1); host[sizeof host - 1] = 0;
    }
    if (!host[0]) { kprintf("ssh: no host\n"); return 1; }
    i++;

    char command[256];
    command[0] = 0;
    for (int k = i; k < argc; k++) {
        if (command[0]) strlcat(command, " ", sizeof command);
        strlcat(command, argv[k], sizeof command);
    }

    int status = 0;
    if (ssh_client_connect(host, port, user, password, command[0] ? command : 0,
                           &status) != 0)
        return 1;
    return status;
}

// ssh-keygen [-f] : one ed25519 key per user, in ~/.ssh like everywhere else
int cmd_sshkeygen(int argc, char **argv) {
    const char *home = users_home();
    uint8_t seed[32], pub[32];
    int force = argc > 1 && !strcmp(argv[1], "-f");
    if (!force && ssh_userkey_load(home, seed, pub) == 0) {
        memset(seed, 0, sizeof seed);
        kprintf("You already have a key (ssh-keygen -f makes a new one):\n");
    } else {
        char comment[64];
        snprintf(comment, sizeof comment, "%s@boltos", users_current()[0] ? users_current() : "root");
        if (ssh_userkey_generate(home, comment) != 0 || ssh_userkey_load(home, seed, pub) != 0) {
            kprintf("ssh-keygen: could not write %s/.ssh/id_ed25519\n", home);
            return 1;
        }
        memset(seed, 0, sizeof seed);
        kprintf("Wrote %s/.ssh/id_ed25519 and id_ed25519.pub.\n", home);
    }
    char comment[64], line[200];
    snprintf(comment, sizeof comment, "%s@boltos", users_current()[0] ? users_current() : "root");
    ssh_userkey_publine(pub, comment, line, sizeof line);
    kprintf("%s\n\nAdd that line to ~/.ssh/authorized_keys on the other machine and\n"
            "`ssh` will log in with it, no password needed.\n", line);
    return 0;
}
