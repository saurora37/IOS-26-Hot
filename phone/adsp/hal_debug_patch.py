#!/usr/bin/env python3
import sys
p = sys.argv[1]
s = open(p, encoding='utf-8').read()
if '/tmp/hotaudio.log' not in s:
    old = "\t(void)write(2, line, (size_t)n);\n}\n"
    new = """\t(void)write(2, line, (size_t)n);
\t{
\t\tint lfd = open("/tmp/hotaudio.log", O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
\t\tif (lfd >= 0) {
\t\t\t(void)write(lfd, line, (size_t)n);
\t\t\tclose(lfd);
\t\t}
\t}
}
"""
    assert old in s, 'say anchor missing'
    s = s.replace(old, new, 1)
if 'start_io object=' not in s:
    old = """\tif (d == NULL || object != d->object) {
\t\treturn kAudioHardwareBadObjectError;
\t}
\tpthread_mutex_lock(&lock);
\tif (d->running++ == 0) {"""
    new = """\tif (d == NULL || object != d->object) {
\t\treturn kAudioHardwareBadObjectError;
\t}
\tsay("hot: audio: start_io object=%u client=%u\\n", (unsigned)object, (unsigned)client);
\tpthread_mutex_lock(&lock);
\tif (d->running++ == 0) {"""
    assert old in s, 'start_io anchor missing'
    s = s.replace(old, new, 1)
if 'stop_io object=' not in s:
    old = """\tif (d == NULL || object != d->object) {
\t\treturn kAudioHardwareBadObjectError;
\t}
\tpthread_mutex_lock(&lock);
\tif (d->running != 0 && --d->running == 0) {"""
    new = """\tif (d == NULL || object != d->object) {
\t\treturn kAudioHardwareBadObjectError;
\t}
\tsay("hot: audio: stop_io object=%u client=%u\\n", (unsigned)object, (unsigned)client);
\tpthread_mutex_lock(&lock);
\tif (d->running != 0 && --d->running == 0) {"""
    assert old in s, 'stop_io anchor missing'
    s = s.replace(old, new, 1)
if 'speaker write_mix' not in s:
    old = """\t} else if (operation == kAudioServerPlugInIOOperationWriteMix && stream == OBJECT_SPEAKER_OUTPUT) {
\t\tint fd = ensure_sink_fd();

\t\tshm_write_speaker(buffer, frames);"""
    new = """\t} else if (operation == kAudioServerPlugInIOOperationWriteMix && stream == OBJECT_SPEAKER_OUTPUT) {
\t\tint fd = ensure_sink_fd();
\t\tstatic unsigned speaker_io_said;
\t\tif (speaker_io_said < 8) {
\t\t\tspeaker_io_said++;
\t\t\tsay("hot: audio: speaker write_mix %u frames (first=%u, sink=%s, shm=%s)\\n",
\t\t\t    (unsigned)frames, speaker_io_said, fd >= 0 ? "open" : "none",
\t\t\t    shm_ptr != NULL ? "attached" : "waiting");
\t\t}
\t\tshm_write_speaker(buffer, frames);"""
    assert old in s, 'do_io anchor missing'
    s = s.replace(old, new, 1)

if 'gsz obj=' not in s:
    old = """static OSStatus
get_property_data_size(AudioServerPlugInDriverRef drv, AudioObjectID object, pid_t client,
    const AudioObjectPropertyAddress *address, UInt32 qualifier_size, const void *qualifier, UInt32 *size)
{
\tif (address == NULL || size == NULL || !has_property(drv, object, client, address)) {"""
    new = """static OSStatus
get_property_data_size(AudioServerPlugInDriverRef drv, AudioObjectID object, pid_t client,
    const AudioObjectPropertyAddress *address, UInt32 qualifier_size, const void *qualifier, UInt32 *size)
{
\tstatic unsigned gsz_calls;
\tif (address != NULL && gsz_calls++ < 200) {
\t\tsay("hot: audio: gsz obj=%u sel=%08x sc=%08x has=%d\\n", (unsigned)object,
\t\t    (unsigned)address->mSelector, (unsigned)address->mScope,
\t\t    (int)has_property(drv, object, client, address));
\t}
\tif (address == NULL || size == NULL || !has_property(drv, object, client, address)) {"""
    assert old in s, 'gsz anchor missing'
    s = s.replace(old, new, 1)
if 'get obj=' not in s:
    old = """static OSStatus
get_property_data(AudioServerPlugInDriverRef drv, AudioObjectID object, pid_t client,
    const AudioObjectPropertyAddress *address, UInt32 qualifier_size, const void *qualifier,
    UInt32 room, UInt32 *size, void *data)
{
\tstruct value v;

\tif (address == NULL || size == NULL || data == NULL || !has_property(drv, object, client, address)) {"""
    new = """static OSStatus
get_property_data(AudioServerPlugInDriverRef drv, AudioObjectID object, pid_t client,
    const AudioObjectPropertyAddress *address, UInt32 qualifier_size, const void *qualifier,
    UInt32 room, UInt32 *size, void *data)
{
\tstruct value v;
\tstatic unsigned get_calls;

\tif (address != NULL && get_calls++ < 200) {
\t\tsay("hot: audio: get obj=%u sel=%08x sc=%08x room=%u has=%d\\n", (unsigned)object,
\t\t    (unsigned)address->mSelector, (unsigned)address->mScope, (unsigned)room,
\t\t    (int)has_property(drv, object, client, address));
\t}
\tif (address == NULL || size == NULL || data == NULL || !has_property(drv, object, client, address)) {"""
    assert old in s, 'get anchor missing'
    s = s.replace(old, new, 1)
if 'set obj=' not in s:
    old = """static OSStatus
set_property_data(AudioServerPlugInDriverRef drv, AudioObjectID object, pid_t client,
    const AudioObjectPropertyAddress *address, __unused UInt32 qualifier_size, __unused const void *qualifier,
    UInt32 size, const void *data)
{
\tBoolean settable = false;

\tif (address == NULL || data == NULL || is_property_settable(drv, object, client, address, &settable) != 0) {"""
    new = """static OSStatus
set_property_data(AudioServerPlugInDriverRef drv, AudioObjectID object, pid_t client,
    const AudioObjectPropertyAddress *address, __unused UInt32 qualifier_size, __unused const void *qualifier,
    UInt32 size, const void *data)
{
\tBoolean settable = false;
\tstatic unsigned set_calls;

\tif (address != NULL && set_calls++ < 200) {
\t\tsay("hot: audio: set obj=%u sel=%08x sc=%08x size=%u\\n", (unsigned)object,
\t\t    (unsigned)address->mSelector, (unsigned)address->mScope, (unsigned)size);
\t}
\tif (address == NULL || data == NULL || is_property_settable(drv, object, client, address, &settable) != 0) {"""
    assert old in s, 'set anchor missing'
    s = s.replace(old, new, 1)

open(p, 'w', encoding='utf-8').write(s)
print('hal_debug_patch: patched', p)
