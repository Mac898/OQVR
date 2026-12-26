/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The way back to Android from a launch that stops after it has begun to stop
 * things: qkx_execute() records in struct qkx_undo what it has stopped so far,
 * and every exit undoes exactly that, once, through qkx_undo_all(). Nothing
 * here touches hardware by itself, so a host test runs it with recording
 * functions (tests/unwind).
 */
#ifndef QKX_UNWIND_H
#define QKX_UNWIND_H

/* A NULL call: not stopped by this run, so never started again. */
struct qkx_undo {
	/* Set only after dwc3_gadget_suspend() succeeded. The gadget's resume
	 * writes controller registers without looking at in_lpm: with the
	 * controller's clocks off that can hang the CPU. */
	int (*usb_resume)(void *dwc);
	bool (*usb_clocks_off)(void *dwc);	/* asked right before it */
	void *usb;
	int (*gpu_resume)(struct device *dev);
	struct device *gpu;
	int (*mcu_resume)(struct device *dev);
	struct device *mcu;
	void (*thaw_users)(void);
};

/* Undo what u records and forget it (a second call does nothing). thaw_data
 * wipes the handoff's key page and thaws /data; it copes with no handoff.
 * Userspace runs again last: until the MCU driver's resume has been called its
 * open and ioctl do not wait for a resume, so a tracking service would use a
 * driver that is still stopped. That resume allocates memory, hence after
 * /data's thaw. Returns the GPU's resume result, 0 without one. */
static inline int qkx_undo_all(struct qkx_undo *u, void (*thaw_data)(void))
{
	int gpu = 0, ret;

	if (u->usb_resume && u->usb_clocks_off(u->usb)) {
		/* It went to low power by itself since: Android's own driver
		 * starts the gadget again, at the latest at the next plug-in. */
		pr_emerg("quest_kexec: unwind: DWC3 is in low power now; gadget not resumed\n");
	} else if (u->usb_resume) {
		ret = u->usb_resume(u->usb);
		pr_emerg("quest_kexec: unwind: DWC3 gadget resume returned %d\n", ret);
	}
	if (u->gpu_resume) {
		gpu = u->gpu_resume(u->gpu);
		pr_emerg("quest_kexec: unwind: GPU resume returned %d\n", gpu);
	}
	thaw_data();
	if (u->mcu_resume) {
		ret = u->mcu_resume(u->mcu);
		pr_emerg("quest_kexec: unwind: syncboss resume returned %d\n", ret);
	}
	if (u->thaw_users)
		u->thaw_users();
	*u = (struct qkx_undo){ };
	return gpu;
}

#endif
