// SPDX-License-Identifier: GPL-3.0-or-later
//
// The screen's parts about Linux's storage, and their jobs: the read-write volume every launch needs (create in one of
// the sizes that fit, check, delete; Volume has the rules in words), and the read-only add-on image. Every run of the
// volume tool is a job of its own (Jobs), so a delete never meets a create and a launch never checks a volume that is
// still being written.
package org.openquestvr.userspace;

import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.SharedPreferences;
import android.os.BatteryManager;
import android.os.PowerManager;
import android.view.View;
import android.widget.Button;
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
    private final TextView addonState;
    private final Switch addonForLinux;
    // Whether a launch can use the volume, or why not; the way on after one Linux could not use; the sizes to create.
    private final TextView needState;
    private final Button needRetry;
    private final LinearLayout needSizes;

    VolumeSection(MainActivity activity, Widgets w) {
        app = activity.getApplicationContext();
        prefs = Settings.prefs(app);
        this.w = w;
        state = w.text("Last result: " + prefs.getString(Volume.PREF_STATE, "not checked yet"));
        addonState = w.text("Last result: " + prefs.getString(Volume.PREF_ADDON_STATE, "not checked yet"));
        addonForLinux = w.option(Volume.OPT_ADDON, "Use SteamVR");
        needState = w.text("Not checked yet");
        needSizes = w.column();
        needSizes.setPadding(0, 0, 0, 0);
        needRetry = w.plain("Try again", new View.OnClickListener() {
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
        needRetry.setVisibility(View.GONE);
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

    // One fixed-size file in Android's storage that Linux uses as its writable disk: whether a launch can use it, the
    // sizes to create while there is none, check, delete, and the last result.
    void addVolume(LinearLayout c) {
        c.addView(w.heading("Storage for Linux"));
        c.addView(needState);
        c.addView(needRetry);
        c.addView(needSizes);
        FlowRow r = w.flow();
        r.addView(w.button("Check", new Runnable() {
            @Override
            public void run() {
                job("check", null);
                need();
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
        c.addView(state);
    }

    // One button per size, greyed with the numbers when that size cannot be made. CHOSEN runs before the create's steps.
    private void addSizes(LinearLayout c, Volume.Result r, final Runnable chosen) {
        String room = Volume.room(r);
        if (room != null) {
            c.addView(w.note(room));
        }
        for (final int gib : Volume.CHOICE_GIB) {
            String no = Volume.choiceRefusal(r, gib);
            Button b = w.plain("Create " + gib + " GiB", new View.OnClickListener() {
                @Override
                public void onClick(View v) {
                    chosen.run();
                    choose(gib);
                }
            });
            b.setEnabled(no == null);
            c.addView(b);
            if (no != null) {
                c.addView(w.note(no));
            }
        }
    }

    // A launch without storage: the sizes to create, in a dialog. The create's progress is on the Storage page.
    static void offer(final Volume.Result r) {
        Screen.dialog(new Screen.Work() {
            @Override
            public void run(final MainActivity a) {
                final AlertDialog[] d = new AlertDialog[1];
                LinearLayout c = a.volumes.w.column();
                a.volumes.addSizes(c, r, new Runnable() {
                    @Override
                    public void run() {
                        d[0].dismiss();
                        a.showPage(MainActivity.STORAGE);
                    }
                });
                d[0] = new AlertDialog.Builder(a).setTitle("Linux needs storage").setView(c)
                        .setNegativeButton("Cancel", null).create();
                a.show(d[0]);
            }
        });
    }

    // A size chosen: the battery and the tool's `state` (it writes nothing), then the confirmation, so that the user is
    // never asked to confirm a create that cannot happen.
    private void choose(final int gib) {
        String refused = Volume.batteryRefusal(batteryPercent());
        String running = Jobs.running();
        if (refused != null || running != null) {
            Screen.refusal("No storage was made", refused != null ? refused : Jobs.busy(running));
            return;
        }
        background("volume", new Runnable() {
            @Override
            public void run() {
                String why = Volume.choiceRefusal(need(), gib);
                if (why != null) {
                    Screen.refusal("No storage was made", why);
                    return;
                }
                Screen.dialog(new Screen.Work() {
                    @Override
                    public void run(MainActivity a) {
                        a.volumes.confirmCreate(gib);
                    }
                });
            }
        });
    }

    private void confirmCreate(final int gib) {
        w.confirm("Create " + gib + " GiB of storage for Linux?", "This takes several minutes. Keep the headset on "
                + "and the app open.\n\n"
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
                                    Screen.refusal("No storage was made", why);
                                } else {
                                    create(gib);
                                }
                            }
                        });
                    }
                });
    }

    // The create, with its progress. The wake lock keeps a headset that is taken off from sleeping part-way; Android
    // drops it with the app's process. `follow` also takes the tool's lock: a create that outlives the app is known to
    // the next one.
    private void create(int gib) {
        PowerManager.WakeLock lock = ((PowerManager) app.getSystemService(Context.POWER_SERVICE))
                .newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "oqvr:volume");
        // The limit is only for a create that hangs: the largest volume takes minutes.
        lock.acquire(CREATE_MS);
        Volume.Result r;
        try {
            r = job("create " + gib * 1024 + " follow", new Say() {
                @Override
                public void say(final String line) {
                    Screen.post(new Screen.Work() {
                        @Override
                        public void run(MainActivity a) {
                            a.volumes.showProgress("Creating: " + line);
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
        } else {
            Screen.refusal("No storage was made", r.summary());
        }
        need();
    }

    private void showProgress(String text) {
        needState.setText(text);
        needSizes.removeAllViews();
    }

    private void delete() {
        // A create whose app was closed may still be writing the file this would remove.
        String why = Volume.storageRefusal(need());
        if (why != null) {
            Screen.refusal("The storage was not deleted", why);
            return;
        }
        Volume.Result r = job("delete", null);
        if (!r.passed()) {
            Screen.refusal("The storage was not deleted", r.summary());
        }
        need();
    }

    // One run of the volume tool (off the UI thread); its summary becomes the screen's last result, but for `state`: a
    // look before a launch says nothing about the volume's contents and must not replace what a check found.
    private Volume.Result job(String args, Say progress) {
        String verb = args.split(" ")[0];
        Volume.Result r = tool("the volume's " + verb, args, progress);
        volumeBytes = Checklist.volume(r, volumeBytes);
        final String text = verb + ": " + r.summary();
        final boolean kept = !verb.equals("state");
        if (kept) {
            prefs.edit().putString(Volume.PREF_STATE, text).apply();
        }
        Screen.post(new Screen.Work() {
            @Override
            public void run(MainActivity a) {
                if (kept) {
                    a.volumes.state.setText("Last result: " + text);
                }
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

    // --- the volume a launch needs ------------------------------------------------------------------------------------

    // The tool's `state` (reads only, off the UI thread), shown on the Storage page.
    Volume.Result need() {
        final Volume.Result r = job("state", null);
        if (r.passed() && "none".equals(r.facts.get("volume"))) {
            // The volume Linux could not mount is gone.
            prefs.edit().remove(Volume.PREF_FAILED).commit();
        }
        Screen.post(new Screen.Work() {
            @Override
            public void run(MainActivity a) {
                a.volumes.showNeed(r);
            }
        });
        return r;
    }

    private void showNeed(Volume.Result r) {
        boolean missing = Volume.missing(r);
        String why = missing ? "None yet" : refusal(r);
        needState.setText(why != null ? why : "Ready" + Volume.sizeText(r));
        needRetry.setVisibility(Volume.launchRefusal(r) == null && why != null ? View.VISIBLE : View.GONE);
        needSizes.removeAllViews();
        if (missing) {
            addSizes(needSizes, r, new Runnable() {
                @Override
                public void run() {
                }
            });
        }
    }

    // Why a launch cannot start with the volume as `state` R has it, or null: also when the last session's Linux could
    // not use it.
    String refusal(Volume.Result r) {
        String why = Volume.launchRefusal(r);
        return why != null ? why : Volume.failedRefusal(prefs.getString(Volume.PREF_FAILED, null));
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
