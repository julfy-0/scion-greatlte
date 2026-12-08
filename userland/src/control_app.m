/*
 * greatloader -- Galaxy Note8 (greatlte) HakiOS Control App.
 */
#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>
#import <AudioToolbox/AudioToolbox.h>
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <math.h>
#include <net/if.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;

#define SIOCGA80211 0xc02869c9u

struct apple80211req_hdr {
	char req_if_name[16];
	int32_t req_type;
	int32_t req_val;
	uint32_t req_len;
	uint64_t req_data;
};

static int read_sysctl_int(const char *name, int fallback) {
	int val = fallback;
	size_t sz = sizeof(val);
	if (sysctlbyname(name, &val, &sz, NULL, 0) != 0) return fallback;
	return val;
}

static NSString *read_wifi_info(void) {
	NSString *ipStr = @"No IP";
	struct ifaddrs *ifaddr = NULL;
	if (getifaddrs(&ifaddr) == 0) {
		for (struct ifaddrs *ifa = ifaddr; ifa != NULL; ifa = ifa->ifa_next) {
			if (ifa->ifa_addr && ifa->ifa_addr->sa_family == AF_INET &&
			    strcmp(ifa->ifa_name, "en0") == 0) {
				char buf[INET_ADDRSTRLEN] = "";
				struct sockaddr_in *sa = (struct sockaddr_in *)ifa->ifa_addr;
				inet_ntop(AF_INET, &sa->sin_addr, buf, sizeof(buf));
				ipStr = [NSString stringWithUTF8String:buf];
				break;
			}
		}
		freeifaddrs(ifaddr);
	}
	int fd = socket(AF_INET, SOCK_DGRAM, 0);
	NSString *ssidStr = @"Disconnected";
	int rssi = 0;
	if (fd >= 0) {
		char ssid[33] = "";
		struct apple80211req_hdr req;
		memset(&req, 0, sizeof(req));
		strlcpy(req.req_if_name, "en0", sizeof(req.req_if_name));
		req.req_type = 1;
		req.req_len = 32;
		req.req_data = (uint64_t)(uintptr_t)ssid;
		if (ioctl(fd, SIOCGA80211, &req) == 0 && req.req_len > 0 && req.req_len <= 32) {
			ssid[req.req_len] = 0;
			ssidStr = [NSString stringWithUTF8String:ssid];
		}
		uint8_t rbuf[64] = {0};
		memset(&req, 0, sizeof(req));
		strlcpy(req.req_if_name, "en0", sizeof(req.req_if_name));
		req.req_type = 16;
		req.req_len = sizeof(rbuf);
		req.req_data = (uint64_t)(uintptr_t)rbuf;
		if (ioctl(fd, SIOCGA80211, &req) == 0) {
			rssi = *(int32_t *)(rbuf + 12);
		}
		close(fd);
	}
	if (rssi != 0) {
		return [NSString stringWithFormat:@"SSID: %@ (%d dBm)\nen0 IP: %@", ssidStr, rssi, ipStr];
	}
	return [NSString stringWithFormat:@"SSID: %@\nen0 IP: %@", ssidStr, ipStr];
}

static NSString *read_battery_info(void) {
	int soc = read_sysctl_int("kern.hakios.battery_soc", -1);
	int mv = read_sysctl_int("kern.hakios.battery_voltage_mv", -1);
	int ma = read_sysctl_int("kern.hakios.battery_current_ma", 0);
	int temp = read_sysctl_int("kern.hakios.battery_temperature_c", -273);
	int chg = read_sysctl_int("kern.hakios.battery_charging", 0);
	int ext = read_sysctl_int("kern.hakios.battery_charger_present", 0);
	double watts = (mv > 0) ? ((double)mv * (double)ma) / 1000000.0 : 0.0;
	NSString *state = chg ? @"Charging" : (ext ? @"Plugged (Full/Idle)" : @"Discharging");
	return [NSString stringWithFormat:
	    @"Level: %d%%  |  State: %@\n"
	    @"Voltage: %d mV  |  Current: %+d mA (%.2f W)\n"
	    @"Temp: %d C",
	    soc, state, mv, ma, watts, temp];
}

static NSString *read_audio_info(void) {
	id session = ((id (*)(id, SEL))objc_msgSend)((id)objc_getClass("AVAudioSession"), sel_registerName("sharedInstance"));
	id outputs = session ? ((id (*)(id, SEL))objc_msgSend)(((id (*)(id, SEL))objc_msgSend)(session, sel_registerName("currentRoute")), sel_registerName("outputs")) : nil;
	float vol = session ? ((float (*)(id, SEL))objc_msgSend)(session, sel_registerName("outputVolume")) : -1.0f;
	NSMutableString *s = [NSMutableString stringWithFormat:@"Output Volume: %.0f%%\n", vol * 100.0f];
	if (outputs && [outputs count] > 0) {
		for (id port in outputs) {
			id ptype = ((id (*)(id, SEL))objc_msgSend)(port, sel_registerName("portType"));
			id pname = ((id (*)(id, SEL))objc_msgSend)(port, sel_registerName("portName"));
			[s appendFormat:@"Active Route: %@ (%@)\n", pname ?: @"?", ptype ?: @"?"];
		}
	} else {
		[s appendString:@"Active Route: None\n"];
	}
	return [s stringByTrimmingCharactersInSet:[NSCharacterSet newlineCharacterSet]];
}

@class InjectionPickerVC;

@interface ControlVC : UIViewController
@property (nonatomic, strong) UILabel *sysLabel;
@property (nonatomic, strong) UILabel *batLabel;
@property (nonatomic, strong) UILabel *netLabel;
@property (nonatomic, strong) UILabel *audLabel;
@property (nonatomic, strong) UILabel *argsLabel;
@property (nonatomic, strong) NSTimer *refreshTimer;
@end

/* a scrollable picker with checkboxes: enable + disable OpenGL ES injection per app, plus permissions + boot-args */
@interface InjectionPickerVC : UITableViewController
@property (nonatomic, strong) NSMutableArray<NSMutableDictionary *> *apps;
@property (nonatomic, strong) NSMutableSet<NSString *> *enabled;   /* app exec names currently in kern.exec_inject eagl group */
@property (nonatomic, copy) NSString *bootargs;
@end

@implementation InjectionPickerVC

#define EAGL_LIB @"/redwood/lib/libhakios-eagl.dylib"

/* parse kern.exec_inject: find the ";"-group whose library is EAGL_LIB, return its app names */
static NSMutableSet<NSString *> *enabled_apps(NSString *conf) {
	NSMutableSet<NSString *> *out = [NSMutableSet set];
	for (NSString *group in [conf componentsSeparatedByString:@";"]) {
		NSArray<NSString *> *words = [[group stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]]
		    componentsSeparatedByCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
		if (words.count >= 1 && [words[0] isEqualToString:EAGL_LIB]) {
			for (NSUInteger i = 1; i < words.count; i++)
				if (words[i].length) [out addObject:words[i]];
		}
	}
	return out;
}

static int write_kern_exec_inject(NSString *conf) {
	const char *c = [conf UTF8String] ?: "";
	return sysctlbyname("kern.exec_inject", NULL, NULL, (void *)(uintptr_t)c, strlen(c) + 1) == 0 ? 0 : errno;
}

- (void)viewDidLoad {
	[super viewDidLoad];
	self.title = @"OpenGL ES injection";
	[self.tableView registerClass:[UITableViewCell class] forCellReuseIdentifier:@"c"];
	/* a Done button */
	[self.navigationItem setRightBarButtonItem:[[UIBarButtonItem alloc] initWithTitle:@"Done"
	    style:UIBarButtonItemStyleDone target:self action:@selector(onDone)]];
	[self.navigationItem setLeftBarButtonItem:[[UIBarButtonItem alloc] initWithTitle:@"Respring"
	    style:UIBarButtonItemStylePlain target:self action:@selector(onRespringSelf)]];

	char inject[2048]; size_t sz = sizeof(inject) - 1; memset(inject, 0, sizeof(inject));
	if (sysctlbyname("kern.exec_inject", inject, &sz, NULL, 0) != 0) inject[0] = 0;
	inject[sizeof(inject) - 1] = 0;
	NSString *conf = [NSString stringWithUTF8String:inject];
	/* stash the full conf so toggles can re-emit it without dropping other groups */
	objc_setAssociatedObject(self, "fullconf", conf, OBJC_ASSOCIATION_COPY_NONATOMIC);
	self.enabled = enabled_apps(conf);

	char args[1024] = ""; sz = sizeof(args) - 1;
	sysctlbyname("kern.bootargs", args, &sz, NULL, 0); args[sizeof(args) - 1] = 0;
	self.bootargs = [NSString stringWithUTF8String:args];

	/* build app list */
	NSFileManager *fm = [NSFileManager defaultManager];
	NSMutableArray<NSString *> *roots = [NSMutableArray arrayWithArray:@[@"/Applications", @"/private/var/Applications", @"/private/var/jb/Applications"]];
	NSString *bundles = @"/private/var/containers/Bundle/Application";
	NSArray<NSString *> *uuids = [fm contentsOfDirectoryAtPath:bundles error:NULL];
	for (NSString *u in uuids ?: @[]) [roots addObject:[bundles stringByAppendingPathComponent:u]];

	NSMutableArray<NSMutableDictionary *> *apps = [NSMutableArray array];
	for (NSString *root in roots) {
		NSArray<NSString *> *kids = [fm contentsOfDirectoryAtPath:root error:NULL];
		for (NSString *k in kids ?: @[]) {
			if (![k hasSuffix:@".app"]) continue;
			NSString *appPath = [root stringByAppendingPathComponent:k];
			NSDictionary *info = [NSDictionary dictionaryWithContentsOfFile:[appPath stringByAppendingPathComponent:@"Info.plist"]];
			if (!info) continue;
			NSString *exec = info[@"CFBundleExecutable"] ?: [[k lastPathComponent] stringByDeletingPathExtension];
			NSString *disp = info[@"CFBundleDisplayName"] ?: info[@"CFBundleName"] ?: exec;
			NSString *bid = info[@"CFBundleIdentifier"] ?: @"";
			id caps = info[@"UIRequiredDeviceCapabilities"];
			NSString *capsStr = @"";
			if ([caps isKindOfClass:[NSArray class]]) capsStr = [caps componentsJoinedByString:@","];
			else if ([caps isKindOfClass:[NSDictionary class]]) capsStr = [((NSDictionary *)caps).allKeys componentsJoinedByString:@","];
			NSString *minIOS = info[@"MinimumOSVersion"] ?: @"";
			NSString *signedStr = @"unsigned";
			if ([fm fileExistsAtPath:[appPath stringByAppendingPathComponent:@"SignedByEsign"]]) signedStr = @"SignedByEsign";
			else if ([fm fileExistsAtPath:[appPath stringByAppendingPathComponent:@"_CodeSignature"]]) signedStr = @"_CodeSignature";
			NSMutableDictionary *row = [NSMutableDictionary dictionaryWithDictionary:@{
			    @"name": disp, @"exec": exec, @"bid": bid, @"path": appPath, @"caps": capsStr ?: @"",
			    @"minIOS": minIOS, @"signed": signedStr}];
			[apps addObject:row];
		}
	}
	[apps sortUsingComparator:^NSComparisonResult(NSDictionary *a, NSDictionary *b) { return [a[@"name"] caseInsensitiveCompare:b[@"name"]]; }];
	self.apps = apps;
}

- (NSInteger)numberOfSectionsInTableView:(UITableView *)tv { return 2; }
- (NSInteger)tableView:(UITableView *)tv numberOfRowsInSection:(NSInteger)sec { return sec == 0 ? 1 : self.apps.count; }
- (NSString *)tableView:(UITableView *)tv titleForHeaderInSection:(NSInteger)sec { return sec == 0 ? @"Boot-args + injection" : @"Apps (checkbox = OpenGL ES injection enabled)"; }

- (NSString *)tableView:(UITableView *)tv titleForFooterInSection:(NSInteger)sec {
	if (sec != 1) return nil;
	return @"Permissions shown: CFBundleIdentifier, MinimumOSVersion, UIRequiredDeviceCapabilities, signature. Match key = executable name (CFBundleExecutable).";
}

- (CGFloat)tableView:(UITableView *)tv heightForRowAtIndexPath:(NSIndexPath *)ip { return ip.section == 0 ? 140 : 64; }

- (UITableViewCell *)tableView:(UITableView *)tv cellForRowAtIndexPath:(NSIndexPath *)ip {
	UITableViewCell *cell = [tv dequeueReusableCellWithIdentifier:@"c" forIndexPath:ip];
	if (ip.section == 0) {
		cell.textLabel.numberOfLines = 0;
		cell.textLabel.font = [UIFont monospacedSystemFontOfSize:11 weight:UIFontWeightRegular];
		NSString *conf = (NSString *)objc_getAssociatedObject(self, "fullconf");
		cell.textLabel.text = [NSString stringWithFormat:
		    @"kern.bootargs:\n%@\n\nkern.exec_inject:\n%@", self.bootargs ?: @"", conf ?: @""];
		cell.selectionStyle = UITableViewCellSelectionStyleNone;
		return cell;
	}
	NSDictionary *row = self.apps[ip.row];
	NSString *exec = row[@"exec"];
	cell.textLabel.text = row[@"name"];
	cell.textLabel.font = [UIFont boldSystemFontOfSize:15];
	cell.detailTextLabel.text = [NSString stringWithFormat:@"exec=%@  id=%@\nmin iOS %@  sign=%@  caps=%@",
	    exec, row[@"bid"], row[@"minIOS"], row[@"signed"], [row[@"caps"] length] ? row[@"caps"] : @"(none)"];
	cell.detailTextLabel.numberOfLines = 2;
	cell.detailTextLabel.font = [UIFont monospacedSystemFontOfSize:10 weight:UIFontWeightRegular];
	UISwitch *sw = [[UISwitch alloc] init];
	sw.on = [self.enabled containsObject:exec];
	sw.tag = ip.row;
	[sw addTarget:self action:@selector(onToggle:) forControlEvents:UIControlEventValueChanged];
	cell.accessoryView = sw;
	cell.selectionStyle = UITableViewCellSelectionStyleNone;
	return cell;
}

- (void)onToggle:(UISwitch *)sw {
	NSDictionary *row = self.apps[sw.tag];
	NSString *exec = row[@"exec"];
	if (sw.on) [self.enabled addObject:exec]; else [self.enabled removeObject:exec];
	/* rebuild kern.exec_inject, preserving non-eagl groups, replacing eagl group with current enabled set */
	NSString *full = (NSString *)objc_getAssociatedObject(self, "fullconf");
	NSMutableArray<NSString *> *groups = [NSMutableArray array];
	NSMutableArray<NSString *> *kept = [NSMutableArray array];
	for (NSString *g in [full componentsSeparatedByString:@";"]) {
		NSString *trimmed = [g stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
		if (!trimmed.length) continue;
		NSArray<NSString *> *w = [trimmed componentsSeparatedByCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
		NSString *lib = w.count ? w[0] : @"";
		if (lib.length && ![lib isEqualToString:EAGL_LIB]) [kept addObject:trimmed];
	}
	[groups addObjectsFromArray:kept];
	if (self.enabled.count) {
		NSString *eagl = [EAGL_LIB stringByAppendingString:@" "];
		eagl = [eagl stringByAppendingString:[[self.enabled allObjects] componentsJoinedByString:@" "]];
		[groups addObject:eagl];
	}
	NSMutableString *newconf = [NSMutableString string];
	for (NSUInteger i = 0; i < groups.count; i++) { if (i) [newconf appendString:@";"]; [newconf appendString:groups[i]]; }
	int err = write_kern_exec_inject(newconf);
	if (err != 0) {
		if (sw.on) [self.enabled removeObject:exec]; else [self.enabled addObject:exec];
		[self.tableView reloadData];
		UIAlertController *ac = [UIAlertController alertControllerWithTitle:@"kern.exec_inject write failed"
		    message:[NSString stringWithFormat:@"%s (%d)", strerror(err), err] preferredStyle:UIAlertControllerStyleAlert];
		[ac addAction:[UIAlertAction actionWithTitle:@"OK" style:UIAlertActionStyleDefault handler:nil]];
		[self presentViewController:ac animated:YES completion:nil];
		return;
	}
	objc_setAssociatedObject(self, "fullconf", newconf, OBJC_ASSOCIATION_COPY_NONATOMIC);
	NSString *prefDir = @"/var/mobile/Library/Preferences";
	[[NSFileManager defaultManager] createDirectoryAtPath:prefDir withIntermediateDirectories:YES attributes:nil error:nil];
	NSString *eaglList = self.enabled.count ? [[self.enabled allObjects] componentsJoinedByString:@" "] : @"";
	[eaglList writeToFile:[prefDir stringByAppendingPathComponent:@"com.hakios.eagl_apps"]
	           atomically:YES encoding:NSUTF8StringEncoding error:nil];
	[self.tableView reloadData];
}

- (void)onRespringSelf {
	/* respring SpringBoard so injection re-reads kern.exec_inject on next launch */
	int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_ALL, 0}; size_t sz = 0;
	if (sysctl(mib, 4, NULL, &sz, NULL, 0) == 0 && sz > 0) {
		struct kinfo_proc *kp = malloc(sz);
		if (kp && sysctl(mib, 4, kp, &sz, NULL, 0) == 0) {
			size_t n = sz / sizeof(struct kinfo_proc);
			for (size_t i = 0; i < n; i++) if (strcmp(kp[i].kp_proc.p_comm, "SpringBoard") == 0) kill(kp[i].kp_proc.p_pid, SIGTERM);
		}
		free(kp);
	}
}

- (void)onDone { [self dismissViewControllerAnimated:YES completion:nil]; }

@end


@implementation ControlVC

- (UILabel *)addCardWithTitle:(NSString *)title inStack:(UIStackView *)stack {
	UIView *card = [[UIView alloc] init];
	card.backgroundColor = [UIColor colorWithRed:0.11 green:0.14 blue:0.18 alpha:1.0];
	card.layer.cornerRadius = 12;
	card.translatesAutoresizingMaskIntoConstraints = NO;

	UILabel *hdr = [[UILabel alloc] init];
	hdr.text = title;
	hdr.font = [UIFont boldSystemFontOfSize:12];
	hdr.textColor = [UIColor colorWithRed:0.45 green:0.75 blue:1.0 alpha:1.0];
	hdr.translatesAutoresizingMaskIntoConstraints = NO;
	[card addSubview:hdr];

	UILabel *body = [[UILabel alloc] init];
	body.numberOfLines = 0;
	body.font = [UIFont monospacedSystemFontOfSize:13 weight:UIFontWeightRegular];
	body.textColor = [UIColor whiteColor];
	body.translatesAutoresizingMaskIntoConstraints = NO;
	[card addSubview:body];

	[NSLayoutConstraint activateConstraints:@[
		[hdr.topAnchor constraintEqualToAnchor:card.topAnchor constant:12],
		[hdr.leadingAnchor constraintEqualToAnchor:card.leadingAnchor constant:14],
		[hdr.trailingAnchor constraintEqualToAnchor:card.trailingAnchor constant:-14],
		[body.topAnchor constraintEqualToAnchor:hdr.bottomAnchor constant:6],
		[body.leadingAnchor constraintEqualToAnchor:card.leadingAnchor constant:14],
		[body.trailingAnchor constraintEqualToAnchor:card.trailingAnchor constant:-14],
		[body.bottomAnchor constraintEqualToAnchor:card.bottomAnchor constant:-12],
	]];
	[stack addArrangedSubview:card];
	return body;
}

- (UIButton *)makeButton:(NSString *)title color:(UIColor *)color action:(SEL)sel {
	UIButton *b = [UIButton buttonWithType:UIButtonTypeSystem];
	[b setTitle:title forState:UIControlStateNormal];
	[b setTitleColor:[UIColor whiteColor] forState:UIControlStateNormal];
	b.titleLabel.font = [UIFont boldSystemFontOfSize:16];
	b.backgroundColor = color;
	b.layer.cornerRadius = 12;
	[b.heightAnchor constraintEqualToConstant:48].active = YES;
	[b addTarget:self action:sel forControlEvents:UIControlEventTouchUpInside];
	return b;
}

- (void)viewDidLoad {
	[super viewDidLoad];
	self.view.backgroundColor = [UIColor colorWithRed:0.05 green:0.07 blue:0.09 alpha:1.0];

	UIScrollView *scroll = [[UIScrollView alloc] init];
	scroll.translatesAutoresizingMaskIntoConstraints = NO;
	[self.view addSubview:scroll];

	UIStackView *stack = [[UIStackView alloc] init];
	stack.translatesAutoresizingMaskIntoConstraints = NO;
	stack.axis = UILayoutConstraintAxisVertical;
	stack.spacing = 12;
	[scroll addSubview:stack];

	UILayoutGuide *safe = self.view.safeAreaLayoutGuide;
	[NSLayoutConstraint activateConstraints:@[
		[scroll.topAnchor constraintEqualToAnchor:safe.topAnchor],
		[scroll.bottomAnchor constraintEqualToAnchor:safe.bottomAnchor],
		[scroll.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor],
		[scroll.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor],
		[stack.topAnchor constraintEqualToAnchor:scroll.topAnchor constant:16],
		[stack.bottomAnchor constraintEqualToAnchor:scroll.bottomAnchor constant:-24],
		[stack.leadingAnchor constraintEqualToAnchor:scroll.leadingAnchor constant:16],
		[stack.trailingAnchor constraintEqualToAnchor:scroll.trailingAnchor constant:-16],
		[stack.widthAnchor constraintEqualToAnchor:scroll.widthAnchor constant:-32],
	]];

	UILabel *title = [[UILabel alloc] init];
	title.text = @"greatloader";
	title.font = [UIFont boldSystemFontOfSize:26];
	title.textColor = [UIColor whiteColor];
	[stack addArrangedSubview:title];

	UILabel *sub = [[UILabel alloc] init];
	sub.text = @"Samsung Galaxy Note8 (SM-N950FD / greatlte)";
	sub.font = [UIFont systemFontOfSize:13];
	sub.textColor = [UIColor colorWithWhite:0.65 alpha:1.0];
	[stack addArrangedSubview:sub];

	[stack addArrangedSubview:[self makeButton:@"Restart"
	    color:[UIColor colorWithRed:0.13 green:0.45 blue:0.85 alpha:1.0]
	    action:@selector(onRestart)]];
	[stack addArrangedSubview:[self makeButton:@"Reboot to TWRP Recovery"
	    color:[UIColor colorWithRed:0.80 green:0.18 blue:0.18 alpha:1.0]
	    action:@selector(onTwrp)]];
	[stack addArrangedSubview:[self makeButton:@"Respring"
	    color:[UIColor colorWithRed:0.75 green:0.42 blue:0.10 alpha:1.0]
	    action:@selector(onRespring)]];
	[stack addArrangedSubview:[self makeButton:@"Rebuild Icon Cache (uicache)"
	    color:[UIColor colorWithRed:0.35 green:0.32 blue:0.68 alpha:1.0]
	    action:@selector(onUicache:)]];

	/* userland injection: add an app to a library injected at launch (kern.exec_inject) */
	UILabel *injHdr = [[UILabel alloc] init];
	injHdr.text = @"USERLAND INJECTION";
	injHdr.font = [UIFont boldSystemFontOfSize:12];
	injHdr.textColor = [UIColor colorWithRed:0.45 green:0.75 blue:1.0 alpha:1.0];
	[stack addArrangedSubview:injHdr];

	[stack addArrangedSubview:[self makeButton:@"OpenGL ES injection…"
	    color:[UIColor colorWithRed:0.20 green:0.45 blue:0.30 alpha:1.0]
	    action:@selector(onPickApp:)]];
	[stack addArrangedSubview:[self makeButton:@"Show injection"
	    color:[UIColor colorWithRed:0.20 green:0.25 blue:0.32 alpha:1.0]
	    action:@selector(onShowInjection)]];

	self.sysLabel = [self addCardWithTitle:@"SYSTEM & SOC" inStack:stack];
	self.batLabel = [self addCardWithTitle:@"BATTERY & CHARGER (MAX77865)" inStack:stack];
	self.netLabel = [self addCardWithTitle:@"WI-FI (BCM4361)" inStack:stack];
	self.audLabel = [self addCardWithTitle:@"AUDIO" inStack:stack];
	self.argsLabel = [self addCardWithTitle:@"KERNEL BOOT-ARGS" inStack:stack];

	[self refreshAll];
}

- (void)viewDidAppear:(BOOL)animated {
	[super viewDidAppear:animated];
	[self refreshAll];
	[self.refreshTimer invalidate];
	self.refreshTimer = [NSTimer scheduledTimerWithTimeInterval:2.0 target:self selector:@selector(refreshAll) userInfo:nil repeats:YES];
}

- (void)viewWillDisappear:(BOOL)animated {
	[super viewWillDisappear:animated];
	[self.refreshTimer invalidate];
	self.refreshTimer = nil;
}

- (void)refreshAll {
	uint64_t mem = 0;
	size_t sz = sizeof(mem);
	sysctlbyname("hw.memsize", &mem, &sz, NULL, 0);
	int cpus = 0;
	sz = sizeof(cpus);
	sysctlbyname("hw.activecpu", &cpus, &sz, NULL, 0);
	struct timeval bt = {0}, now = {0};
	sz = sizeof(bt);
	sysctlbyname("kern.boottime", &bt, &sz, NULL, 0);
	gettimeofday(&now, NULL);
	long up = (long)(now.tv_sec - bt.tv_sec);

	int tBig = read_sysctl_int("kern.hakios.temp.big_mc", -273000);
	int tLit = read_sysctl_int("kern.hakios.temp.little_mc", -273000);
	int tGpu = read_sysctl_int("kern.hakios.temp.g3d_mc", -273000);
	int tMax = read_sysctl_int("kern.hakios.temp.max_mc", -273000);
	NSString *tempLine = (tMax > -273000)
	    ? [NSString stringWithFormat:@"\nTemp: Big %.1f C | Lit %.1f C | GPU %.1f C | Max %.1f C",
	          tBig / 1000.0, tLit / 1000.0, tGpu / 1000.0, tMax / 1000.0]
	    : @"";

	self.sysLabel.text = [NSString stringWithFormat:@"SoC: Exynos 8895  |  Cores: %d\nRAM: %.2f GiB  |  Uptime: %ldm %lds%@",
	    cpus, (double)mem / (1024.0 * 1024.0 * 1024.0), up / 60, up % 60, tempLine];
	self.batLabel.text = read_battery_info();
	self.netLabel.text = read_wifi_info();
	self.audLabel.text = read_audio_info();

	char args[1024] = "";
	sz = sizeof(args) - 1;
	sysctlbyname("kern.bootargs", args, &sz, NULL, 0);
	self.argsLabel.text = [NSString stringWithUTF8String:args];
}

/* kern.exec_inject: "LIBRARY NAME... [; LIBRARY NAME...]" (kern, CTLFLAG_RW); read now */
static NSString *inject_conf(void) {
	char buf[2048];
	size_t sz = sizeof(buf) - 1;
	memset(buf, 0, sizeof(buf));
	if (sysctlbyname("kern.exec_inject", buf, &sz, NULL, 0) != 0) {
		return @"";
	}
	buf[sizeof(buf) - 1] = 0;
	return [NSString stringWithUTF8String:buf];
}

- (void)onPickApp:(UIButton *)btn {
	(void)btn;
	/* scrollable picker with checkboxes (enable + disable), permissions, boot-args */
	InjectionPickerVC *pvc = [[InjectionPickerVC alloc] initWithStyle:UITableViewStyleGrouped];
	UINavigationController *nav = [[UINavigationController alloc] initWithRootViewController:pvc];
	nav.modalPresentationStyle = UIModalPresentationFormSheet;
	[self presentViewController:nav animated:YES completion:nil];
}

- (void)onShowInjection {
	NSString *cur = inject_conf();
	UIAlertController *ac = [UIAlertController alertControllerWithTitle:@"kern.exec_inject"
	    message:(cur.length ? cur : @"(empty)") preferredStyle:UIAlertControllerStyleAlert];
	[ac addAction:[UIAlertAction actionWithTitle:@"OK" style:UIAlertActionStyleDefault handler:nil]];
	[self presentViewController:ac animated:YES completion:nil];
}

- (void)onRespring {
	int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_ALL, 0};
	size_t sz = 0;
	if (sysctl(mib, 4, NULL, &sz, NULL, 0) == 0 && sz > 0) {
		struct kinfo_proc *kp = malloc(sz);
		if (kp && sysctl(mib, 4, kp, &sz, NULL, 0) == 0) {
			size_t n = sz / sizeof(struct kinfo_proc);
			for (size_t i = 0; i < n; i++) {
				if (strcmp(kp[i].kp_proc.p_comm, "SpringBoard") == 0) {
					kill(kp[i].kp_proc.p_pid, SIGTERM);
				}
			}
		}
		free(kp);
	}
}

- (void)onUicache:(UIButton *)btn {
	[btn setTitle:@"Running uicache..." forState:UIControlStateNormal];
	btn.enabled = NO;
	dispatch_async(dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		pid_t pid = 0;
		int status = -1;
		char *const argv[] = {"/var/jb/usr/bin/uicache", "-a", NULL};
		int rc = posix_spawn(&pid, "/var/jb/usr/bin/uicache", NULL, NULL, argv, environ);
		if (rc == 0 && pid > 0) {
			waitpid(pid, &status, 0);
		}
		dispatch_async(dispatch_get_main_queue(), ^{
			btn.enabled = YES;
			[btn setTitle:(rc == 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0)
			    ? @"uicache Done" : @"uicache Failed" forState:UIControlStateNormal];
		});
	});
}

- (void)onRestart {
	UIAlertController *ac = [UIAlertController alertControllerWithTitle:@"Restart?"
	    message:@"Warm PMU reset back into HakiOS."
	    preferredStyle:UIAlertControllerStyleAlert];
	[ac addAction:[UIAlertAction actionWithTitle:@"Cancel" style:UIAlertActionStyleCancel handler:nil]];
	[ac addAction:[UIAlertAction actionWithTitle:@"Restart" style:UIAlertActionStyleDestructive handler:^(UIAlertAction *a) {
		(void)a;
		sysctlbyname("kern.hakios.say", NULL, NULL, "reboot", 6);
	}]];
	[self presentViewController:ac animated:YES completion:nil];
}

- (void)onTwrp {
	UIAlertController *ac = [UIAlertController alertControllerWithTitle:@"Reboot to TWRP?"
	    message:@"Warm PMU reset into TWRP recovery with pmsg-ramoops-0 preserved."
	    preferredStyle:UIAlertControllerStyleAlert];
	[ac addAction:[UIAlertAction actionWithTitle:@"Cancel" style:UIAlertActionStyleCancel handler:nil]];
	[ac addAction:[UIAlertAction actionWithTitle:@"Reboot to TWRP" style:UIAlertActionStyleDestructive handler:^(UIAlertAction *a) {
		(void)a;
		sysctlbyname("kern.hakios.say", NULL, NULL, "twrp", 4);
	}]];
	[self presentViewController:ac animated:YES completion:nil];
}

@end

@interface AppDelegate : UIResponder <UIApplicationDelegate>
@property (nonatomic, strong) UIWindow *window;
@end

@implementation AppDelegate
- (BOOL)application:(UIApplication *)application didFinishLaunchingWithOptions:(NSDictionary *)opts {
	(void)application; (void)opts;
	self.window = [[UIWindow alloc] initWithFrame:[UIScreen mainScreen].bounds];
	self.window.rootViewController = [[ControlVC alloc] init];
	[self.window makeKeyAndVisible];
	return YES;
}
- (BOOL)application:(UIApplication *)app openURL:(NSURL *)url options:(NSDictionary *)opts {
	(void)app; (void)opts;
	if ([[url host] isEqualToString:@"twrp"]) {
		sysctlbyname("kern.hakios.say", NULL, NULL, "twrp", 4);
	} else if ([[url host] isEqualToString:@"reboot"]) {
		sysctlbyname("kern.hakios.say", NULL, NULL, "reboot", 6);
	}
	return YES;
}
@end

int main(int argc, char **argv) {
	@autoreleasepool {
		return UIApplicationMain(argc, argv, nil, NSStringFromClass([AppDelegate class]));
	}
}
