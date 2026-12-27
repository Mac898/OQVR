// SPDX-License-Identifier: GPL-3.0-or-later
//
// The screen's parts about Linux's storage, and their jobs: the read-write volume (create with a size, check, delete;
// Volume has the rules in words), the part of the Storage page that asks for one when a launch needs it (Volume.REQUIRED),
// and the read-only add-on image. Every run of the volume tool is a job of its own (Jobs), so a delete never meets a
// create and a launch never checks a volume that is still being written.
package org.openquestvr.userspace;

import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.SharedPreferences;
import android.os.BatteryManager;
import android.os.PowerManager;
import android.text.InputType;
import android.view.View;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.Switch;
import android.widget.TextView;

final class VolumeSection {
    private static final long CREATE_MS = 2 * 60 * 60 * 1000L;
    // What the last look found, for the checklist: a size, or Checklist's UNKNOWN, NONE or THERE.
    static volatile long volumeBytes = Checklist.UNKNOWN;
    static volatile long addonBytes = Checklist.UNKNOWN;

    private final Context app;
    private final SharedPreferences prefs;
    private final Widgets w;

    private final TextView state;
    private final TextView battery;
    private final EditText size;
    private final TextView addonState;
    private final Switch addonForLinux;
    private final Switch forLinux;
    // The part shown when a launch needs the volume.
    private final TextView needState;
    private final Button needRetry;
    private final Button[] needChoice = new Button[Volume.CHOICE_GIB.length];
    private final TextView[] needWhy = new TextView[Volume.CHOICE_GIB.length];

    VolumeSection(MainActivity activity, Widgets w) {
        app = activity.getApplicationContext();
        prefs = Settings.prefs(app);
        this.w = w;
        state = w.text("Last result: " + prefs.getString(Volume.PREF_STATE, "not checked yet"));
        battery = w.text("");
        size = w.field("GiB, " + Volume.MIN_GIB + " to " + Volume.MAX_GIB, InputType.TYPE_CLASS_NUMBER);
        size.setText(Integer.toString(Volume.DEFAULT_GIB));
        addonState = w.text("Last result: " + prefs.getString(Volume.PREF_ADDON_STATE, "not checked yet"));
        addonForLinux = w.option(Volume.OPT_ADDON, "Use SteamVR");
        forLinux = w.option(Volume.OPT_FOR_LINUX, "Use this storage");
        needState = w.text("not checked yet");
        needRetry = w.plain("Try the volume again", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                prefs.edit().remove(Volume.PREF_FAILED).apply();
                say("volume: the next launch tries it again");
                background("volume", new Runnable() {
                    @Override
                    public void run() {
                        need();
                    }
                });
            }
        });
        showBattery();
    }

    private void say(String line) {
        Screen.say(app, line);
    }

    private void background(String what, Runnable job) {
        Screen.background(app, what, job);
    }

    private Launcher launcher() {
        return new Launcher(app, prefs, Screen.sayer(app));
    }

    // --- the read-write volume ----------------------------------------------------------------------------------------

    // One fixed-size file in Android's storage that Linux uses as its writable disk: its last result, the battery
    // level, create, check, delete, and whether the launch gives it to Linux.
    void addVolume(LinearLayout c) {
        c.addView(w.heading("Storage for Linux"));
        c.addView(w.note("Keeps pairings, settings, games and logs between sessions."));
        if (Volume.REQUIRED) {
            c.addView(needed());
        }
        c.addView(state);
        c.addView(battery);
        FlowRow r = w.flow();
        if (Volume.SIZE_CHOICE) {
            r.addView(size);
        }
        String create = Volume.SIZE_CHOICE ? "Create (GiB)" : "Create " + Volume.DEFAULT_GIB + " GiB";
        r.addView(w.plain(create, new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                createTyped();
            }
        }));
        r.addView(w.button("Check", new Runnable() {
            @Override
            public void run() {
                // Without a volume: whether its place would take one (read only)
                if ("no volume".equals(job("check", null).stop)) {
                    job("probe", null);
                }
            }
        }));
        r.addView(w.plain("Delete", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                w.confirm("Delete Linux's storage?", "Everything Linux kept on it is lost.", "Delete",
                        new Runnable() {
                            @Override
                            public void run() {
                                background("volume", new Runnable() {
                                    @Override
                                    public void run() {
                                        delete();
                                    }
                                });
                            }
                        });
            }
        }));
        c.addView(r);
        if (!Volume.REQUIRED) {
            c.addView(forLinux);
            c.addView(w.note(Volume.WARNING));
        }
    }

    private void createTyped() {
        int least = Volume.REQUIRED ? Volume.LAUNCH_MIN_MIB : Volume.MIN_GIB * 1024;
        String mib = Volume.sizeMib(size.getText().toString(), least);
        if (mib == null) {
            Screen.refusal("No volume was made", "The size must be a whole number of GiB, " + (least + 1023) / 1024
                    + " to " + Volume.MAX_GIB);
            return;
        }
        choose(mib);
    }

    // A size chosen: the battery and the tool's `state` (it writes nothing), then the confirmation, so that the user is
    // never asked to confirm a create that cannot happen.
    private void choose(final String mib) {
        showBattery();
        String refused = Volume.batteryRefusal(batteryPercent());
        String running = Jobs.running();
        if (refused != null || running != null) {
            Screen.refusal("No volume was made", refused != null ? refused : Jobs.busy(running));
            return;
        }
        background("volume", new Runnable() {
            @Override
            public void run() {
                String why = Volume.choiceRefusal(need(), Integer.parseInt(mib) / 1024);
                if (why != null) {
                    Screen.refusal("No volume was made", why);
                    return;
                }
                Screen.dialog(new Screen.Work() {
                    @Override
                    public void run(MainActivity a) {
                        a.volumes.confirmCreate(mib);
                    }
                });
            }
        });
    }

    private void confirmCreate(final String mib) {
        int gib = Integer.parseInt(mib) / 1024;
        w.confirm("Create " + gib + " GiB of storage for Linux?", "This takes several minutes. Keep the headset on and "
                + "charged, and the app open.\n\n"
                + Volume.WARNING, "Create",
                new Runnable() {
                    @Override
                    public void run() {
                        background("volume", new Runnable() {
                            @Override
                            public void run() {
                                // Checked again right before the write starts.
                                String why = Volume.batteryRefusal(batteryPercent());
                                if (why != null) {
                                    Screen.refusal("No volume was made", why);
                                } else {
                                    create(mib);
                                }
                            }
                        });
                    }
                });
    }

    // The create, with its progress. The wake lock keeps a headset that is taken off from sleeping part-way; Android
    // drops it with the app's process. `follow` also takes the tool's lock: a create that outlives the app is known to
    // the next one.
    private void create(String mib) {
        PowerManager.WakeLock lock = ((PowerManager) app.getSystemService(Context.POWER_SERVICE))
                .newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "open-quest-vr:volume");
        // The limit is only for a create that hangs: the largest volume takes minutes.
        lock.acquire(CREATE_MS);
        Volume.Result r;
        try {
            r = job("create " + mib + " follow", new Say() {
                @Override
                public void say(final String line) {
                    Screen.post(new Screen.Work() {
                        @Override
                        public void run(MainActivity a) {
                            a.volumes.showProgress("Making the volume: " + line);
                        }
                    });
                }
            });
        } finally {
            if (lock.isHeld()) {
                lock.release();
            }
        }
        if (r.passed()) {
            say("volume: made and checked");
            // The next launch gives a new volume to Linux; the switch turns that off.
            prefs.edit().putBoolean(Volume.OPT_FOR_LINUX, true).commit();
            Settings.changed(app);
            Screen.post(new Screen.Work() {
                @Override
                public void run(MainActivity a) {
                    a.volumes.forLinux.setChecked(true);
                    a.showChecklist();
                }
            });
        } else {
            Screen.refusal("The volume was not made", r.summary());
        }
        need();
    }

    private void showProgress(String text) {
        state.setText(text);
        needState.setText(text);
        for (Button b : needChoice) {
            if (b != null) {
                b.setEnabled(false);
            }
        }
    }

    private void delete() {
        // A create whose app was closed may still be writing the file this would remove.
        String why = Volume.storageRefusal(need());
        if (why != null) {
            Screen.refusal("The volume was not deleted", why);
            return;
        }
        Volume.Result r = job("delete", null);
        if (!r.passed()) {
            Screen.refusal("The volume was not deleted", r.summary());
        }
        need();
    }

    // One run of the volume tool (off the UI thread); its summary becomes the screen's volume line.
    private Volume.Result job(String args, Say progress) {
        String verb = args.split(" ")[0];
        Volume.Result r = tool("the volume's " + verb, args, progress);
        volumeBytes = Checklist.volume(r, volumeBytes);
        String p = verb.equals("probe") || verb.equals("state") ? Volume.presence(r) : null;
        final String text = verb + ": " + (p != null ? p + "; " : "") + r.summary();
        prefs.edit().putString(Volume.PREF_STATE, text).apply();
        Screen.post(new Screen.Work() {
            @Override
            public void run(MainActivity a) {
                a.volumes.state.setText("Last result: " + text);
                a.volumes.showBattery();
                a.showChecklist();
            }
        });
        return r;
    }

    private Volume.Result tool(String what, String args, Say progress) {
        String running = Jobs.begin(what);
        if (running != null) {
            Volume.Result r = new Volume.Result();
            r.stop = "not run: " + Jobs.busy(running);
            say("STOP " + what + ": " + r.stop);
            return r;
        }
        try {
            return launcher().volume(args, progress);
        } finally {
            Jobs.end();
        }
    }

    // The battery level in percent from the system's sticky battery broadcast (no permission), -1 if unknown.
    private int batteryPercent() {
        Intent b = app.registerReceiver(null, new IntentFilter(Intent.ACTION_BATTERY_CHANGED));
        if (b == null) {
            return -1;
        }
        int level = b.getIntExtra(BatteryManager.EXTRA_LEVEL, -1);
        int scale = b.getIntExtra(BatteryManager.EXTRA_SCALE, -1);
        return level < 0 || scale <= 0 ? -1 : level * 100 / scale;
    }

    // UI thread.
    private void showBattery() {
        int pct = batteryPercent();
        battery.setText("Battery: " + (pct < 0 ? "unknown" : pct + " %")
                + (Volume.batteryRefusal(pct) == null ? "" : " (too low to create a volume)"));
    }

    // --- the volume a launch needs ------------------------------------------------------------------------------------

    // What is there, and one button per size, greyed with the numbers while that size cannot be made.
    private View needed() {
        LinearLayout c = w.column();
        c.setPadding(0, 0, 0, 0);
        c.addView(needState);
        // After a launch whose Linux could not mount the volume: launches are refused until this is pressed.
        needRetry.setVisibility(View.GONE);
        c.addView(needRetry);
        for (int i = 0; i < needChoice.length; i++) {
            final int gib = Volume.CHOICE_GIB[i];
            needChoice[i] = w.plain("Create " + gib + " GiB: " + Volume.CHOICE_NAME[i], new View.OnClickListener() {
                @Override
                public void onClick(View v) {
                    choose(Integer.toString(gib * 1024));
                }
            });
            needChoice[i].setEnabled(false);
            c.addView(needChoice[i]);
            needWhy[i] = w.note("");
            c.addView(needWhy[i]);
        }
        return c;
    }

    // The tool's `state` (reads only, off the UI thread), shown on the Storage page when a launch needs the volume.
    Volume.Result need() {
        final Volume.Result r = job("state", null);
        if (r.passed() && "none".equals(r.facts.get("volume"))) {
            // The volume Linux could not mount is gone.
            prefs.edit().remove(Volume.PREF_FAILED).commit();
        }
        if (Volume.REQUIRED) {
            Screen.post(new Screen.Work() {
                @Override
                public void run(MainActivity a) {
                    a.volumes.showNeed(r);
                }
            });
        }
        return r;
    }

    private void showNeed(Volume.Result r) {
        String why = Volume.launchRefusal(r, Volume.LAUNCH_MIN_MIB);
        String failed = why == null ? failed() : null;
        needState.setText(why != null ? why : failed != null ? failed : "Ready: " + Volume.presence(r));
        needRetry.setVisibility(failed != null ? View.VISIBLE : View.GONE);
        for (int i = 0; i < needChoice.length; i++) {
            String no = Volume.choiceRefusal(r, Volume.CHOICE_GIB[i]);
            needChoice[i].setEnabled(no == null);
            needChoice[i].setVisibility(why == null ? View.GONE : View.VISIBLE);
            needWhy[i].setText(no == null ? "" : no);
            needWhy[i].setVisibility(why == null || no == null ? View.GONE : View.VISIBLE);
        }
    }

    // Why the last session's failure with the volume refuses a launch, or null.
    private String failed() {
        return Volume.remembersFailure() ? Volume.failedRefusal(prefs.getString(Volume.PREF_FAILED, null)) : null;
    }

    // Why a launch that needs the volume cannot start, or null (off the UI thread).
    String launchRefusal() {
        String need = Volume.launchRefusal(need(), Volume.LAUNCH_MIN_MIB);
        return need != null ? need : failed();
    }

    // --- the read-only add-on image -----------------------------------------------------------------------------------

    // A squashfs of programs the user supplies: SteamVR (SteamVrSection makes and imports it) or an image pushed with
    // adb. It is kept in the app's place in Android's storage; Linux mounts it read-only. Its last result, the check,
    // the delete, and whether the launch gives it to Linux.
    void addSteamVr(LinearLayout c) {
        c.addView(addonState);
        FlowRow r = w.flow();
        r.addView(addonButton("Check", "check"));
        r.addView(w.plain("Delete", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                w.confirm("Delete SteamVR from the headset?", "Import it again to use Steam Link.", "Delete",
                        new Runnable() {
                            @Override
                            public void run() {
                                background("add-on", new Runnable() {
                                    @Override
                                    public void run() {
                                        addonJob("delete");
                                    }
                                });
                            }
                        });
            }
        }));
        c.addView(r);
        c.addView(addonForLinux);
    }

    // On the Advanced page: another image in SteamVR's place.
    void addPushed(LinearLayout c) {
        c.addView(w.heading("Your own add-on image"));
        c.addView(w.note("A squashfs pushed to " + Volume.ADDON_PUSHED + ". It takes SteamVR's place on the Storage page."));
        FlowRow r = w.flow();
        r.addView(addonButton("Import pushed", "import"));
        c.addView(r);
    }

    private Button addonButton(String label, final String verb) {
        return w.button(label, new Runnable() {
            @Override
            public void run() {
                addonJob(verb);
            }
        });
    }

    private void addonJob(String verb) {
        Volume.Result r = tool("the add-on's " + verb, "addon-" + verb, null);
        if (r.passed()) {
            addonBytes = verb.equals("delete") ? Checklist.NONE : Math.max(addonBytes, Checklist.THERE);
        }
        addonChanged(app, verb + ": " + r.summary(), false);
    }

    // The add-on's last result; USE: a new one is installed, and the next launch gives it to Linux.
    static void addonChanged(Context app, final String text, final boolean use) {
        SharedPreferences.Editor e = Settings.prefs(app).edit().putString(Volume.PREF_ADDON_STATE, text);
        if (use) {
            e.putBoolean(Volume.OPT_ADDON, true);
        }
        e.commit();
        if (use) {
            addonBytes = Checklist.THERE;
            Settings.changed(app);
        }
        Screen.post(new Screen.Work() {
            @Override
            public void run(MainActivity a) {
                a.volumes.addonState.setText("Last result: " + text);
                if (use) {
                    a.volumes.addonForLinux.setChecked(true);
                }
                a.showChecklist();
            }
        });
    }
}
