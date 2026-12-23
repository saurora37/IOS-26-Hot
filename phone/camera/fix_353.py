#!/usr/bin/env python3
p = 'src/inject_media.c'
s = open(p).read()

old = '''static BOOL
audio_source_start(id self, SEL selector, id *error)
{
	BOOL started = ((BOOL (*)(id, SEL, id *))original_audio_source_start)(self, selector, error);
	id made = error != NULL ? *error : NULL;
	static bool said;

	if (started || made == NULL || ((long (*)(id, SEL))objc_msgSend)(made, sel_registerName("code")) != ERROR_NO_SUCH_THING) {
		return started;
	}
	*error = NULL;                  /* (autoreleased by the capture stack: not ours to give back) */
	if (!said) {
		said = true;
		say("hakios: mediaserverd: there is no capture audio on this phone: the session's audio source gives nothing, "
		    "and the camera runs without it\\n");
	}
	return true;
}'''

new = '''static BOOL
audio_source_start(id self, SEL selector, id *error)
{
	BOOL started = ((BOOL (*)(id, SEL, id *))original_audio_source_start)(self, selector, error);
	id made = error != NULL ? *error : NULL;
	static bool said;

	if (started) {
		return started;
	}
	if (made != NULL) {
		long code = ((long (*)(id, SEL))objc_msgSend)(made, sel_registerName("code"));
		if (!said) {
			said = true;
			say("hakios: mediaserverd: capture audio source start failed with 0x%lx (%ld): the camera runs without it\\n",
			    (unsigned long)code, code);
		}
	}
	if (error != NULL) {
		*error = NULL;          /* (autoreleased by the capture stack: not ours to give back) */
	}
	return true;
}'''

if new in s:
    pass
elif old in s:
    s = s.replace(old, new, 1)
else:
    raise SystemExit('fix_353: audio_source_start anchor missing')
open(p, 'w').write(s)