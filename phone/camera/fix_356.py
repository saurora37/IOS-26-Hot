p = 'src/inject_media.c'
s = open(p, encoding='utf-8').read()

if 'Raphael audio skip' in s:
    raise SystemExit('already applied')

anchor = '''static BOOL
probe_graph_add_node(id self, SEL selector, id node, id *error)
{
    BOOL ok = ((BOOL (*)(id, SEL, id, id *))original_graph_add_node)(self, selector, node, error);'''
if anchor not in s:
    raise SystemExit('fix_356: add_node anchor missing')
new = '''static void *raphael_audio_skipped[32];
static void *raphael_cam_graphs[16];

static void
raphael_note_audio_skip(id node)
{
    int i;
    for (i = 0; i < 32; i++) {
        if (raphael_audio_skipped[i] == (void *)node) return;
        if (raphael_audio_skipped[i] == NULL) { raphael_audio_skipped[i] = (void *)node; return; }
    }
}

static void
raphael_note_cam_graph(id graph)
{
    int i;
    if (graph == NULL) return;
    for (i = 0; i < 16; i++) {
        if (raphael_cam_graphs[i] == (void *)graph) return;
        if (raphael_cam_graphs[i] == NULL) { raphael_cam_graphs[i] = (void *)graph; return; }
    }
}

static bool
raphael_is_cam_graph(id graph)
{
    int i;
    if (graph == NULL) return false;
    for (i = 0; i < 16; i++) {
        if (raphael_cam_graphs[i] == (void *)graph) return true;
    }
    return false;
}

static bool
raphael_is_audio_skipped(id node)
{
    int i;
    if (node == NULL) return false;
    for (i = 0; i < 32; i++) {
        if (raphael_audio_skipped[i] == (void *)node) return true;
    }
    return false;
}

static id
raphael_output_owner(id output)
{
    SEL nsel;
    Class cls;
    if (output == NULL) return NULL;
    nsel = sel_registerName("node");
    cls = object_getClass(output);
    if (cls != Nil && class_respondsToSelector(cls, nsel)) {
        id owner = ((id (*)(id, SEL))objc_msgSend)(output, nsel);
        if (owner != nil) return owner;
    }
    return NULL;
}

static bool
raphael_output_is_skipped(id output)
{
    int i;
    Class c;
    id owner;
    if (output == NULL) return false;
    owner = raphael_output_owner(output);
    if (owner != NULL) return raphael_is_audio_skipped(owner);
    for (i = 0; i < 32 && raphael_audio_skipped[i] != NULL; i++) {
        /* match pointer against raw ivar slots of BWNodeOutput and its superclasses */
        for (c = object_getClass(output); c != Nil; c = class_getSuperclass(c)) {
            unsigned count = 0, j;
            Ivar *ivs = class_copyIvarList(c, &count);
            for (j = 0; j < count; j++) {
                const char *type = ivar_getTypeEncoding(ivs[j]);
                if (type != NULL && type[0] == '@') {
                    void *slot = *(void **)((char *)output + ivar_getOffset(ivs[j]));
                    if (slot == raphael_audio_skipped[i]) { if (ivs != NULL) free(ivs); return true; }
                }
            }
            if (ivs != NULL) free(ivs);
        }
    }
    return false;
}

static BOOL
probe_graph_add_node(id self, SEL selector, id node, id *error)
{
    const char *ncls = node != NULL ? object_getClassName(node) : NULL;

    if (ncls != NULL && strcmp(ncls, "BWMultiStreamCameraSourceNode") == 0) {
        raphael_note_cam_graph(self);
    }
    if (ncls != NULL && strcmp(ncls, "BWAudioSourceNode") == 0 && raphael_is_cam_graph(self)) {
        raphael_note_audio_skip(node);
        say("hakios: mediaserverd: Raphael audio skip: BWGraph addNode omitted BWAudioSourceNode %p graph=%p\\n", node, self);
        return YES;
    }
    BOOL ok = ((BOOL (*)(id, SEL, id, id *))original_graph_add_node)(self, selector, node, error);'''
s = s.replace(anchor, new, 1)

canchor = '''	BOOL result;

		if (output != NULL && *(id *)((char *)output + 0x10) != NULL) {'''
if canchor not in s:
    raise SystemExit('fix_356: connect anchor missing')
cnew = '''	BOOL result;
	id conn_in_node = input != NULL ? *(id *)((char *)input + 0x38) : nil;

	if (raphael_output_is_skipped(output) || raphael_is_audio_skipped(conn_in_node)) {
		static unsigned said_askip;
		if (said_askip < 12) {
			said_askip++;
			say("hakios: mediaserverd: Raphael audio skip: BWGraph connect skipped output=%p input=%p inNode=%s stage=%u\\n",
			    output, input, conn_in_node != NULL ? object_getClassName(conn_in_node) : "nil", pipelineStage);
		}
		return YES;
	}

		if (output != NULL && *(id *)((char *)output + 0x10) != NULL) {'''
s = s.replace(canchor, cnew, 1)
fwd = 'static IMP original_bwgraph_connect;'
if 'static bool raphael_output_is_skipped(id output);' not in s:
    assert fwd in s, 'fix_356: fwd anchor missing'
    s = s.replace(fwd, 'static bool raphael_output_is_skipped(id output);\nstatic bool raphael_is_audio_skipped(id node);\n\n' + fwd, 1)
open(p, 'w', encoding='utf-8').write(s)
print('fix_356 applied')
