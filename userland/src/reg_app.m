#import <Foundation/Foundation.h>
#include <dlfcn.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

static void ensure_device_name(void) {
	mkdir("/private/var/preferences/SystemConfiguration", 0755);
	mkdir("/private/var/root/Library/Lockdown", 0700);
	void *sc = dlopen("/System/Library/Frameworks/SystemConfiguration.framework/SystemConfiguration", RTLD_NOW);
	if (!sc) return;
	CFStringRef (*copy_cn)(CFTypeRef, CFStringEncoding *) = dlsym(sc, "SCDynamicStoreCopyComputerName");
	CFTypeRef (*prefs_create)(CFAllocatorRef, CFStringRef, CFStringRef) = dlsym(sc, "SCPreferencesCreate");
	Boolean (*set_cn)(CFTypeRef, CFStringRef, CFStringEncoding) = dlsym(sc, "SCPreferencesSetComputerName");
	Boolean (*set_lh)(CFTypeRef, CFStringRef) = dlsym(sc, "SCPreferencesSetLocalHostName");
	Boolean (*commit)(CFTypeRef) = dlsym(sc, "SCPreferencesCommitChanges");
	Boolean (*apply)(CFTypeRef) = dlsym(sc, "SCPreferencesApplyChanges");
	CFStringRef cur = copy_cn ? copy_cn(NULL, NULL) : NULL;
	if (!cur || CFStringGetLength(cur) == 0) {
		if (prefs_create && set_cn && set_lh && commit && apply) {
			CFTypeRef prefs = prefs_create(NULL, CFSTR("hakios"), NULL);
			if (prefs) {
				set_cn(prefs, CFSTR("Galaxy Note8"), kCFStringEncodingUTF8);
				set_lh(prefs, CFSTR("Galaxy-Note8"));
				Boolean c = commit(prefs);
				Boolean a = apply(prefs);
				printf("reg_app: set ComputerName='Galaxy Note8' (commit=%d apply=%d)\n", (int)c, (int)a);
				CFRelease(prefs);
			}
		}
	} else {
		char buf[128] = "";
		CFStringGetCString(cur, buf, sizeof(buf), kCFStringEncodingUTF8);
		printf("reg_app: ComputerName='%s'\n", buf);
	}
	if (cur) CFRelease(cur);
}

int main(int argc, char **argv) {
	@autoreleasepool {
		ensure_device_name();
		Class wsCls = objc_getClass("LSApplicationWorkspace");
		if (!wsCls) {
			printf("reg_app: no LSApplicationWorkspace\n");
			return 1;
		}
		id ws = ((id (*)(id, SEL))objc_msgSend)((id)wsCls, sel_registerName("defaultWorkspace"));
		if (!ws) {
			printf("reg_app: defaultWorkspace nil\n");
			return 1;
		}
		if (argc > 2 && strcmp(argv[1], "-u") == 0) {
			SEL unregApp = sel_registerName("unregisterApplication:");
			BOOL ok = NO;
			if ([ws respondsToSelector:unregApp]) {
				ok = ((BOOL (*)(id, SEL, id))objc_msgSend)(ws, unregApp,
				    [NSURL fileURLWithPath:[NSString stringWithUTF8String:argv[2]]]);
			}
			printf("reg_app: unregisterApplication(%s) -> %d\n", argv[2], (int)ok);
			return ok ? 0 : 1;
		}
		const char *path = argc > 1 ? argv[1] : "/private/var/Applications/HakiosControl.app";
		NSString *nsPath = [NSString stringWithUTF8String:path];
		NSDictionary *info = [NSDictionary dictionaryWithContentsOfFile:[nsPath stringByAppendingPathComponent:@"Info.plist"]];
		NSString *nsBid = argc > 2 ? [NSString stringWithUTF8String:argv[2]] : info[@"CFBundleIdentifier"];
		if (!nsBid) nsBid = @"com.hakios.control";
		NSString *bname = info[@"CFBundleDisplayName"] ?: info[@"CFBundleName"] ?: [[nsPath lastPathComponent] stringByDeletingPathExtension];
		NSString *execName = info[@"CFBundleExecutable"] ?: bname;
		if (execName) {
			chmod([[nsPath stringByAppendingPathComponent:execName] UTF8String], 0755);
		}
		BOOL isSys = (argc <= 1 || [nsBid hasPrefix:@"com.hakios."] || (argc > 3 && strcmp(argv[3], "System") == 0));
		NSMutableDictionary *dict = [@{
			@"CFBundleIdentifier": nsBid,
			@"Path": nsPath,
			@"ApplicationType": isSys ? @"System" : @"User",
			@"BundleName": bname ?: @"App",
			@"CFBundleExecutable": execName ?: @"App",
			@"IsDeletable": isSys ? @NO : @YES,
			@"CodeInfoIdentifier": nsBid,
		} mutableCopy];
		if (!isSys) {
			dict[@"SignerIdentity"] = @"Apple iPhone OS Application Signing";
		}
		if (info[@"CFBundleShortVersionString"]) {
			dict[@"CFBundleShortVersionString"] = info[@"CFBundleShortVersionString"];
		}
		if (info[@"CFBundleVersion"]) {
			dict[@"CFBundleVersion"] = info[@"CFBundleVersion"];
		}
		SEL regDict = sel_registerName("registerApplicationDictionary:");
		BOOL ok = NO;
		if ([ws respondsToSelector:regDict]) {
			ok = ((BOOL (*)(id, SEL, id))objc_msgSend)(ws, regDict, dict);
			printf("reg_app: registerApplicationDictionary(%s) %s (%s) -> %d\n",
			    isSys ? "System" : "User", path, [nsBid UTF8String], (int)ok);
		}
		SEL regApp = sel_registerName("registerApplication:");
		if (!ok && [ws respondsToSelector:regApp]) {
			ok = ((BOOL (*)(id, SEL, id))objc_msgSend)(ws, regApp, [NSURL fileURLWithPath:nsPath]);
			printf("reg_app: registerApplication(URL) %s -> %d\n", path, (int)ok);
		}
		return ok ? 0 : 1;
	}
}
