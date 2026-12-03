// SPDX-License-Identifier: GPL-3.0-or-later
//
// Sha512Crypt against known crypt strings: the specification's own examples and two made with `openssl passwd -6`
// and BusyBox `cryptpw -m sha512` (both gave the same strings), one in the form the app stores. Run by
// in-container.sh before the APK is built; any mismatch fails the build.
package org.openquestvr.userspace;

import java.io.File;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.attribute.PosixFilePermissions;
import java.security.SecureRandom;

public final class Sha512CryptTest {
    private static int failures;

    private static void check(String password, String salt, int rounds, String want) {
        String got = Sha512Crypt.crypt(password, salt, rounds);
        if (!got.equals(want)) {
            failures++;
            System.out.println("FAIL " + salt + " rounds " + rounds + ": " + got);
        }
    }

    public static void main(String[] args) {
        check("Hello world!", "saltstring", 0,
                "$6$saltstring$svn8UoSVapNtMuq1ukKS4tPQd8iKwSMHWjl/O817G3uBnIFNjnQJuesI68u4OTLiBFdcbYEdFCoEOfaS35inz1");
        check("Hello world!", "saltstringsaltstring", 10000, "$6$rounds=10000$saltstringsaltst$"
                + "OW1/O6BYHV6BcXZu8QVeXbDWra3Oeqh0sbHbbMCVNSnCM/UrjmM0Dp8vOuZeHBy/YTBmSK6H9qs/y3RnOaw5v.");
        check("This is just a test", "toolongsaltstring", 5000, "$6$rounds=5000$toolongsaltstrin$"
                + "lQ8jolhgVRVhY4b5pZKaysCLi0QBxGoNeKQzQ3glMhwllF7oGDZxUhx1yxdYcz/e1JSbq3y6JMxxl8audkUEm0");
        check("a very much longer text to encrypt.  This one even stretches over morethan one line.",
                "anotherlongsaltstring", 1400, "$6$rounds=1400$anotherlongsalts$"
                + "POfYwTEok97VWcjxIiSOjiykti.o/pQs.wPvMxQ6Fm7I6IoYN3CmLs66x9t0oSwbtEW7o7UmJEiDwGqd8p4ur1");
        check("we have a short salt string but not a short password", "short", 0,
                "$6$short$qmfj2meTBr5G2EAGIJ4vjX7RpefsD4JzpEyTAeEUJdzdxlBS6pe8gdMHm5zFftaFSj/2p2bjBwyVS9ZhWpLZt.");
        check("123456789012", "Ab3./xYz09QwErTy", RootPassword.ROUNDS, "$6$rounds=100000$Ab3./xYz09QwErTy$"
                + "kUX6/JYJlNtN2orQnGrOZc8M7z7Ue1.CUmZKX8VWr7g8nQ7Gr2ECsZHhh/Q.ctaoQniE/Z2DuSw0xeZrL8h4q.");

        SecureRandom rng = new SecureRandom();
        String salt = Sha512Crypt.newSalt(rng);
        String pw = RootPassword.generate(rng);
        String h = RootPassword.hash(pw, rng);
        if (!salt.matches("[./0-9A-Za-z]{16}") || !pw.matches("[0-9]{12}") || !RootPassword.isHash(h)) {
            failures++;
            System.out.println("FAIL generated salt, password or hash has the wrong form");
        }
        StringBuilder long65 = new StringBuilder();
        while (long65.length() < 65) {
            long65.append('x');
        }
        for (String bad : new String[] {"", "short12", "1234567é", "line\nbreak12", long65.toString()}) {
            if (RootPassword.check(bad) == null) {
                failures++;
                System.out.println("FAIL accepted a bad password (" + bad.length() + " characters)");
            }
        }
        for (String good : new String[] {"correct horse", "with:colon$ok?", long65.substring(1)}) {
            if (RootPassword.check(good) != null) {
                failures++;
                System.out.println("FAIL refused a good password (" + good.length() + " characters)");
            }
        }
        for (String bad : new String[] {"", "*", "!" + h, h + "\n", h + ":", "$5$abc$def", h.replace("$6$", "$6$$")}) {
            if (RootPassword.isHash(bad)) {
                failures++;
                System.out.println("FAIL took a bad string for a hash");
            }
        }
        try {
            File dir = new File(Files.createTempDirectory("rootpw").toFile(), "oqvr-user");
            RootPassword.store(dir, h);
            RootPassword.store(dir, h);
            File f = new File(dir, RootPassword.FILE);
            String body = new String(Files.readAllBytes(f.toPath()), "US-ASCII");
            String mode = PosixFilePermissions.toString(Files.getPosixFilePermissions(f.toPath()));
            if (!body.equals(h + "\n") || !mode.equals("rw-------") || dir.list().length != 1) {
                failures++;
                System.out.println("FAIL stored file: mode " + mode + ", " + dir.list().length + " file(s)");
            }
            boolean refused = false;
            try {
                RootPassword.store(dir, "*");
            } catch (IOException e) {
                refused = true;
            }
            if (!refused) {
                failures++;
                System.out.println("FAIL stored a string that is not a hash");
            }
        } catch (IOException e) {
            failures++;
            System.out.println("FAIL store: " + e);
        }
        System.out.println(failures == 0 ? "Sha512CryptTest: PASS" : "Sha512CryptTest: " + failures + " failure(s)");
        System.exit(failures == 0 ? 0 : 1);
    }
}
