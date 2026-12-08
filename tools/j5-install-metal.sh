#!/bin/bash
# Install the j5y17lte Mali-T830 Metal userland into the iOS root HFS image.
#
#   j5-install-metal.sh ROOT.img PAYLOAD_DIR
#
# PAYLOAD_DIR is the unpacked "metal-ios" CI artifact:
#   plugin/A5MaliMetal.bundle, compiler/a5shader-compile, compiler/a5shader/*,
#   compiler/compiler-launchdaemon.plist
#
# Installs
#   /System/Library/Extensions/A5MaliMetal.bundle
#   /usr/libexec/a5shader-compile, /usr/libexec/a5shader/ (+ generic603.json
#   and companions.json, generated from the image's QuartzCore metallib)
#   /System/Library/LaunchDaemons/com.orhunnx.a5shader-compile.plist
# adds that job (plus CA_IGNORE_MACH_SEND_ERRORS=1 for backboardd, as on the
# A5) to the launchd cache /System/Library/xpc/launchd.plist (one-time backup
# launchd.plist.j5-orig) and drops stale compiler publications.
#
# Everything is prepared as the user (image files are read with j5-hfs.py);
# only the fixed root helper /usr/local/sbin/j5-root-install (tools/
# j5-root-install.sh, see its header) mounts the image and copies the stage.
# The phone is not touched: flash afterwards with
#   tools/j5-flash-userdata.sh --changed ROOT.img
set -euo pipefail
img=$(realpath "$1")
payload=$(realpath "$2")
here=$(cd "$(dirname "$0")/.." && pwd -P)
hfs="$here/tools/j5-hfs.py"
bundle="$payload/plugin/A5MaliMetal.bundle"
comp="$payload/compiler"
for f in "$bundle/A5MaliMetal" "$bundle/Info.plist" "$comp/a5shader-compile" \
         "$comp/a5shader/metal2vulkan" "$comp/a5shader/midgard-compile" \
         "$comp/a5shader/spirv-val" "$comp/a5shader/pairs.json" \
         "$comp/a5shader/profile.json" "$comp/compiler-launchdaemon.plist"; do
	[ -f "$f" ] || { echo "missing $f" >&2; exit 2; }
done
helper=/usr/local/sbin/j5-root-install
[ -x "$helper" ] || { echo "install $helper first (see tools/j5-root-install.sh)" >&2; exit 2; }
# The stage must live under the helper's allowed tree, next to the image.
stage=$(mktemp -d "$(dirname "$img")/.j5stage.XXXXXX")
trap 'rm -rf "$stage"' EXIT
root="$stage/root"
tmp="$stage/tmp"
mkdir -p "$tmp"

echo "== bundle"
install -d -m 0755 "$root/System/Library/Extensions"
cp -r "$bundle" "$root/System/Library/Extensions/A5MaliMetal.bundle"
chmod -R u+rwX,go+rX,go-w "$root/System/Library/Extensions/A5MaliMetal.bundle"

echo "== compiler service"
install -d -m 0755 "$root/usr/libexec/a5shader" "$root/System/Library/LaunchDaemons" \
	"$root/private/var/log" "$root/System/Library/xpc"
install -m 0755 "$comp/a5shader-compile" "$root/usr/libexec/a5shader-compile"
for t in metal2vulkan midgard-compile midgard-generic602 spirv-val; do
	[ -f "$comp/a5shader/$t" ] && install -m 0755 "$comp/a5shader/$t" "$root/usr/libexec/a5shader/$t"
done
for j in pairs.json profile.json; do
	install -m 0644 "$comp/a5shader/$j" "$root/usr/libexec/a5shader/$j"
done
install -m 0644 "$comp/compiler-launchdaemon.plist" \
	"$root/System/Library/LaunchDaemons/com.orhunnx.a5shader-compile.plist"
python3 "$hfs" "$img" get /System/Library/Frameworks/QuartzCore.framework/default.metallib "$tmp/default.metallib"
python3 "$here/tools/j5-make-scaffold603.py" "$tmp/default.metallib" "$root/usr/libexec/a5shader/generic603.json"
python3 "$here/tools/j5-make-companions.py" "$tmp/default.metallib" "$root/usr/libexec/a5shader/companions.json"
chmod 0644 "$root/usr/libexec/a5shader/"*.json

# Precompiled shaders: every request ever harvested from the phone
# (tools/j5-cycle.sh -> work/precomp/store) is compiled here by the same
# metal2vulkan and Midgard backend sources (byte-identical publications),
# so a fresh image does not recompile them on the A53.
echo "== precompiled shaders"
store=${J5_SHADER_STORE:-$here/../../work/precomp/store}
m2v=${J5_M2V:-$here/../m2v/target/release/metal2vulkan}
hostmidgard=${J5_HOST_MIDGARD_DIR:-$here/../../work/hostmidgard}
mesa=${J5_MESA_SOURCE:-$here/../mesa-26.2.4}
if [ -d "$store" ] && [ -x "$m2v" ]; then
	want=$("$here/tools/j5-build-host-midgard.sh" --fingerprint)
	if [ ! -x "$hostmidgard/midgard-generic602" ] || [ "$(cat "$hostmidgard/source.sha256" 2>/dev/null)" != "$want" ]; then
		echo "rebuilding the host Midgard backend (sources changed)"
		"$here/tools/j5-build-host-midgard.sh" "$mesa" "$hostmidgard" | tail -1
	fi
	install -d -m 0755 "$root/private/var/tmp/a5mali-shader-compiled"
	python3 "$here/tools/j5-precompile.py" --metallib "$tmp/default.metallib" \
		--a5shader "$root/usr/libexec/a5shader" --m2v "$m2v" \
		--backend "$hostmidgard/midgard-generic602" "$store" \
		"$root/private/var/tmp/a5mali-shader-compiled" | tail -1
else
	echo "no request store or metal2vulkan; the phone compiles on demand"
fi

echo "== launchd cache"
xpc=/System/Library/xpc
if ! python3 "$hfs" "$img" get "$xpc/launchd.plist.j5-orig" "$tmp/orig.plist" 2>/dev/null; then
	python3 "$hfs" "$img" get "$xpc/launchd.plist" "$tmp/orig.plist"
	install -m 0644 "$tmp/orig.plist" "$root$xpc/launchd.plist.j5-orig"
fi
python3 - "$tmp/orig.plist" "$comp/compiler-launchdaemon.plist" "$root$xpc/launchd.plist" <<'PY'
import plistlib, sys
cache = plistlib.loads(open(sys.argv[1], 'rb').read())
job = plistlib.loads(open(sys.argv[2], 'rb').read())
jobs = cache['LaunchDaemons']
jobs['/System/Library/LaunchDaemons/com.orhunnx.a5shader-compile.plist'] = job
# J5_TRIM_DAEMONS=1: drop boot-time (RunAtLoad/KeepAlive) services that have
# nothing to serve on this phone (Apple Watch pairing, Health, Home, Siri,
# software update), so they do not compete with SpringBoard for the A53s.
import os
if os.environ.get('J5_TRIM_DAEMONS') == '1':
    trim = ['com.apple.appconduitd', 'com.apple.assistantd', 'com.apple.brook.brookcompaniond',
            'com.apple.bulletindistributord', 'com.apple.healthd', 'com.apple.homed',
            'com.apple.magicswitchd.companion', 'com.apple.mobile.softwareupdated',
            'com.apple.nanomediaremotelinkagent', 'com.apple.nanophone.server',
            'com.apple.nanoprefsyncd', 'com.apple.nanoregistryd', 'com.apple.nptocompaniond',
            'com.apple.pairedsyncd', 'com.apple.remotemediaservicesd',
            'com.apple.softwareupdateservicesd',
            # bW (j5top): Visual Voicemail loops without telephony (~1 core);
            # crash reporting/symbolication of the TTS crash loop (~1 core).
            'com.apple.voicemail.vmd', 'com.apple.ReportCrash', 'com.apple.spindump',
            'com.apple.coresymbolicationd',
            # bW: other background CPU users with nothing to serve here.
            'com.apple.aggregated', 'com.apple.announced', 'com.apple.financed',
            'com.apple.healthappd', 'com.apple.intelligenceplatformd',
            'com.apple.itunescloudd', 'com.apple.siriactionsd', 'com.apple.suggestd',
            # bZ/bAA boot: no Bluetooth driver and failing FairPlay; launchd
            # restarted both every few seconds for the whole boot.
            'com.apple.bluetoothd', 'com.apple.fairplayd.H2']
    dropped = [k for k in list(jobs) if k.rsplit('/', 1)[-1][:-6] in trim or
               (jobs[k].get('Label', '') if isinstance(jobs[k], dict) else '').startswith('com.apple.ReportCrash')]
    for k in dropped:
        del jobs[k]
    print('trimmed %d boot daemons' % len(dropped))
    # Speech synthesis audio-unit extensions abort on launch here and are
    # relaunched every few seconds (MacinTalk, Kona, SiriTTS).
    appex = cache.get('AppExtensions', {})
    # bAM: AegirPoster (Astronomy wallpaper) needs an in-process Metal device
    # (only backboardd gets the GPU here) and aborted 35 times in 15 minutes.
    tts = [k for k in list(appex) if any(n in k for n in ('MacinTalkAUSP.appex', 'KonaSynthesizer.appex',
           'SiriTTSSynthesizerAU.appex', 'AegirPoster.appex'))]
    for k in tts:
        del appex[k]
    print('removed %d TTS extensions' % len(tts))
bb = jobs.get('/System/Library/LaunchDaemons/com.apple.backboardd.plist')
if not bb or bb.get('Label') != 'com.apple.backboardd':
    raise SystemExit('backboardd job not found in the launchd cache')
env = dict(bb.get('EnvironmentVariables', {}))
env['CA_IGNORE_MACH_SEND_ERRORS'] = '1'
# J5_GPU_BENCH=1: the Metal provider runs its GPU micro-benchmark in backboardd.
import os
if os.environ.get('J5_GPU_BENCH') == '1':
    env['A5J5_BENCH'] = '1'
else:
    env.pop('A5J5_BENCH', None)
# J5_PLUGIN_ENV="A=1 B=2": extra provider switches for backboardd (e.g.
# A5J5_NO_VARIANTS=1 pins variant 0). Unset keys from earlier runs are kept
# only if listed again.
for k in [k for k in env if k.startswith('A5J5_') and k != 'A5J5_BENCH']:
    del env[k]
for item in os.environ.get('J5_PLUGIN_ENV', '').split():
    if '=' in item and item.startswith('A5J5_'):
        k, v = item.split('=', 1)
        env[k] = v
print('backboardd provider env: %s' % ' '.join('%s=%s' % kv for kv in sorted(env.items()) if kv[0].startswith('A5J5_')))
bb['EnvironmentVariables'] = env
open(sys.argv[3], 'wb').write(plistlib.dumps(cache, fmt=plistlib.FMT_BINARY, sort_keys=False))
print('launchd cache: %d jobs, compiler job added' % len(jobs))
PY
chmod 0644 "$root$xpc/launchd.plist"

# Optional Accessibility > Reduce Transparency (J5_REDUCE_TRANSPARENCY=1;
# off by default, the user keeps the real materials): CoreAnimation then
# draws solid materials instead of the large blur passes.
if [ "${J5_REDUCE_TRANSPARENCY:-0}" = 1 ]; then
	echo "== reduce transparency"
	ax=/private/var/mobile/Library/Preferences/com.apple.Accessibility.plist
	python3 "$hfs" "$img" get "$ax" "$tmp/ax.plist" 2>/dev/null || rm -f "$tmp/ax.plist"
	install -d -m 0755 "$root$(dirname "$ax")"
	python3 - "$tmp/ax.plist" "$root$ax" <<'PY2'
import os, plistlib, sys
src, dst = sys.argv[1:]
prefs = plistlib.loads(open(src, 'rb').read()) if os.path.exists(src) else {}
prefs['EnhancedBackgroundContrastEnabled'] = True
open(dst, 'wb').write(plistlib.dumps(prefs, fmt=plistlib.FMT_BINARY))
print('accessibility: %d keys, EnhancedBackgroundContrastEnabled=1' % len(prefs))
PY2
	chmod 0600 "$root$ax"
	echo "mobile $ax" >> "$stage/owners"
fi

# Optional J5_LSDB=DIR: LaunchServices databases (*.csstore) and
# LastBuildInfo.plist saved from a phone that already registered the same
# apps, so the first boot of the flashed image need not rebuild them (~5 min).
if [ -n "${J5_LSDB:-}" ]; then
	echo "== launchservices database from $J5_LSDB"
	ls=/private/var/mobile/Containers/Data/InternalDaemon/F13C62BE-FBCF-4910-8C38-699A9567EF3E/Library/Caches
	install -d -m 0755 "$root$ls"
	for f in "$J5_LSDB"/*.csstore; do
		# 0644: lsd (mobile) must be able to read it even when the installed
		# root helper predates STAGE/owners (bAC: root:0600 -> EACCES, so lsd
		# rebuilt the whole database on every boot, ~3 min).
		install -m 0644 "$f" "$root$ls/$(basename "$f")"
		echo "mobile $ls/$(basename "$f")" >> "$stage/owners"
	done
	if [ -f "$J5_LSDB/LastBuildInfo.plist" ]; then
		install -d -m 0755 "$root/private/var/installd/Library/MobileInstallation"
		install -m 0644 "$J5_LSDB/LastBuildInfo.plist" "$root/private/var/installd/Library/MobileInstallation/LastBuildInfo.plist"
	fi
fi

# Replace whole trees; compiler publications (also failures) belong to the
# previous compiler, so pending requests are compiled again.
cat > "$stage/delete" <<'EOF'
/System/Library/Extensions/A5MaliMetal.bundle
/usr/libexec/a5shader
/private/var/tmp/a5mali-shader-compiled
/private/var/db/a5shader-cache
EOF
# Optional J5_EXT_UNSIGNED=1: ExtensionKit checks the signature of
# /System/Library/xpc/extensions.plist through the AppleMobileFileIntegrity
# IOService, which this kernel lacks ("Unable to find AMFI"), so the
# extension-point catalog is empty and installd ignores every system appex,
# the PosterBoard wallpaper providers included. Turn the check off and drop
# the LaunchServices database so the appexes are registered again.
if [ "${J5_EXT_UNSIGNED:-0}" = 1 ]; then
	echo "== extensionkit: enforce_xpc_cache_code_signing off"
	ek=/System/Library/FeatureFlags/Domain/ExtensionKit.plist
	python3 "$hfs" "$img" get "$ek" "$tmp/ek.plist"
	install -d -m 0755 "$root$(dirname "$ek")" "$root/private/var/preferences/FeatureFlags/Domain"
	python3 - "$tmp/ek.plist" "$root$ek" "$root/private/var/preferences/FeatureFlags/Domain/ExtensionKit.plist" <<'PY3'
import plistlib, sys
flags = plistlib.loads(open(sys.argv[1], 'rb').read())
flags['enforce_xpc_cache_code_signing'] = {'Enabled': False}
open(sys.argv[2], 'wb').write(plistlib.dumps(flags))
open(sys.argv[3], 'wb').write(plistlib.dumps({'enforce_xpc_cache_code_signing': {'Enabled': False}}))
print('ExtensionKit flags: %d keys, code signing enforcement off' % len(flags))
PY3
	chmod 0644 "$root$ek" "$root/private/var/preferences/FeatureFlags/Domain/ExtensionKit.plist"
	lsc=/private/var/mobile/Containers/Data/InternalDaemon/F13C62BE-FBCF-4910-8C38-699A9567EF3E/Library/Caches
	cat >> "$stage/delete" <<EOF2
$lsc/com.apple.LaunchServices-4035-v2.csstore
$lsc/SystemDataOnly-com.apple.LaunchServices-4035-v2.csstore
EOF2
fi
rm -rf "$tmp"
sudo -n "$helper" "$img" "$stage"
echo "installed; now flash: $here/tools/j5-flash-userdata.sh --changed $img"
