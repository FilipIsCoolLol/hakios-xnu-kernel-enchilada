/* Runs inside SpringBoard, where its ringer controller and mobile preferences live. */
#ifndef HAKIOS_ALERT_SLIDER_H
#define HAKIOS_ALERT_SLIDER_H
static CFRunLoopTimerRef alert_slider_timer;
static int alert_slider_applied = -1;
static int alert_slider_token = -1;
static id alert_ringer;
static id (*alert_ringer_init_original)(id, SEL, id, id);
static id alert_ringer_init(id self, SEL selector, id banner, id sound) {
    id result = alert_ringer_init_original(self, selector, banner, sound);
    if (result && alert_ringer != result) {
        if (alert_ringer) ((void (*)(id, SEL))objc_msgSend)(alert_ringer, sel_registerName("release"));
        alert_ringer = ((id (*)(id, SEL))objc_msgSend)(result, sel_registerName("retain"));
        alert_slider_applied = -1;
        say("hakios: slider: captured native ringer controller %s\n", class_getName(object_getClass(result)));
    }
    return result;
}
static void alert_slider_apply(void) {
    uint64_t state = 0;
    static bool first = true;
    uint32_t status = alert_slider_token < 0 ? 1 : notify_get_state(alert_slider_token, &state);
    if (first) {
        first = false;
        say("hakios: slider: UI poll active, notification status=%u state=%llu\n", status, (unsigned long long)state);
    }
    if (status != NOTIFY_STATUS_OK || state < 1 || state > 3) return;
    int position = (int)state - 1;
    if (position == alert_slider_applied) return;
    const char *problem;
    static const char *last_problem;
    id control = alert_ringer;
    SEL set = sel_registerName("setRingerMuted:"), muted = sel_registerName("isRingerMuted");
    if (!control) { problem = "native ringer setup"; goto waiting; }
    if (!control || !class_getInstanceMethod(object_getClass(control), set)) { problem = "ringer mute setter"; goto waiting; }
    if (!class_getInstanceMethod(object_getClass(control), muted))
        muted = sel_registerName("_accessibilityIsRingerMuted");
    if (!class_getInstanceMethod(object_getClass(control), muted)) { problem = "ringer mute readback"; goto waiting; }
    /* The slider controls haptics in silent mode; ring-mode haptics stay at the user's setting. */
    CFBooleanRef vibrate = position == 1 ? kCFBooleanTrue : kCFBooleanFalse;
    if (position != 2) {
        CFPreferencesSetAppValue(CFSTR("silent-vibrate"), vibrate, CFSTR("com.apple.springboard"));
        if (!CFPreferencesAppSynchronize(CFSTR("com.apple.springboard"))) {
            say("hakios: slider: could not save silent-mode haptics; will retry\n");
            return;
        }
        notify_post("com.apple.springboard.silent-vibrate.changed");
    }
    BOOL silent = position != 2;
    ((void (*)(id, SEL, BOOL))objc_msgSend)(control, set, silent);
    BOOL observed = ((BOOL (*)(id, SEL))objc_msgSend)(control, muted);
    if (observed != silent) {
        problem = "ringer state confirmation"; goto waiting;
    }
    if (alert_slider_applied >= 0) {
        SEL hud = sel_registerName("activateRingerHUDFromMuteSwitch:");
        if (class_getInstanceMethod(object_getClass(control), hud))
            ((void (*)(id, SEL, int))objc_msgSend)(control, hud, silent ? 0 : 1);
    }
    alert_slider_applied = position;
    say("hakios: slider: applied %s, ringer muted=%d, silent haptics=%s\n",
        position == 0 ? "silent" : position == 1 ? "vibrate" : "ring", observed,
        position == 2 ? "unchanged" : position == 1 ? "on" : "off");
    return;
waiting:
    if (last_problem != problem) {
        last_problem = problem;
        say("hakios: slider: waiting for %s\n", problem);
    }
}
static void alert_slider_timer_tick(__unused CFRunLoopTimerRef timer, __unused void *info) {
    alert_slider_apply();
}
static void alert_slider_start(void) {
    Class cls = objc_getClass("SBRingerControl");
    Method init = cls ? class_getInstanceMethod(cls, sel_registerName("initWithBannerManager:soundController:")) : NULL;
    if (!init || method_getNumberOfArguments(init) != 4) {
        say("hakios: slider: native ringer initializer unavailable\n");
        return;
    }
    alert_ringer_init_original = (id (*)(id, SEL, id, id))method_setImplementation(init, (IMP)alert_ringer_init);
    if (notify_register_check("com.hakios.alert-slider", &alert_slider_token) != NOTIFY_STATUS_OK) {
        alert_slider_token = -1;
        say("hakios: slider: could not register for physical position updates\n");
        return;
    }
    alert_slider_timer = CFRunLoopTimerCreate(NULL, CFAbsoluteTimeGetCurrent() + 1, 0.25, 0, 0,
        alert_slider_timer_tick, NULL);
    if (!alert_slider_timer) return;
    CFRunLoopAddTimer(CFRunLoopGetMain(), alert_slider_timer, kCFRunLoopCommonModes);
    say("hakios: slider: waiting for the root-service position and SpringBoard ringer control\n");
}
#endif
