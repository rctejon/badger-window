/* macOS only. screen_state [PID]: is the screen locked or asleep, may we take pictures of it, and which window id does PID have? */
#include <ApplicationServices/ApplicationServices.h>
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv) {
    CFDictionaryRef session = CGSessionCopyCurrentDictionary();
    const void *locked = session == NULL ? NULL : CFDictionaryGetValue(session, CFSTR("CGSSessionScreenIsLocked"));
    printf("locked=%d asleep=%d capture_allowed=%d", locked != NULL && CFBooleanGetValue(locked), CGDisplayIsAsleep(CGMainDisplayID()) != 0,
           CGPreflightScreenCaptureAccess());
    if (session != NULL) CFRelease(session);
    CFArrayRef list = CGWindowListCopyWindowInfo(kCGWindowListOptionAll, kCGNullWindowID);
    for (CFIndex i = 0; argc > 1 && list != NULL && i < CFArrayGetCount(list); i++) {
        CFDictionaryRef w = CFArrayGetValueAtIndex(list, i);
        int pid = 0, id = 0, layer = 0;
        CFNumberGetValue(CFDictionaryGetValue(w, kCGWindowOwnerPID), kCFNumberIntType, &pid);
        CFNumberGetValue(CFDictionaryGetValue(w, kCGWindowNumber), kCFNumberIntType, &id);
        CFNumberGetValue(CFDictionaryGetValue(w, kCGWindowLayer), kCFNumberIntType, &layer);
        CGRect r;
        CGRectMakeWithDictionaryRepresentation(CFDictionaryGetValue(w, kCGWindowBounds), &r);
        if (pid == atoi(argv[1]) && layer == 0 && r.size.width > 200) {
            CFBooleanRef on = CFDictionaryGetValue(w, kCGWindowIsOnscreen);
            printf(" window=%d onscreen=%d", id, on != NULL && CFBooleanGetValue(on));
        }
    }
    if (list != NULL) CFRelease(list);
    printf("\n");
    return 0;
}
