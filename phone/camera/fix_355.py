p = 'src/inject_media.c'
s = open(p, encoding='utf-8').read()
if 'raphael_fig_graph_ready' in s:
    print('fix_355 already applied')
    raise SystemExit(0)

# 1) state variables after original hook declarations
anchor = '    original_fig_graph_finish, original_fig_first_frame;\n'
assert anchor in s, 'hook decl anchor missing'
state = anchor + '''
/* fix_355: hold the preview first-frame callback until graphFinish so the client
 * (Camera.app) sees session running before preview-ready; otherwise its camera
 * switch transition stays stuck on the snapshot blur and later taps/shutter die. */
static volatile int raphael_fig_graph_ready;
static id raphael_fig_session;
static id raphael_pending_ff_self;
static id raphael_pending_ff_node;
static SEL raphael_pending_ff_sel;
static BOOL raphael_pending_ff_timed_out;
'''
s = s.replace(anchor, state, 1)

# 2) mark graph not ready when a graph is prepared
old_prepare = '''probe_fig_graph_prepare(id self, SEL selector, id graph)
{
    static unsigned said;
'''
new_prepare = '''probe_fig_graph_prepare(id self, SEL selector, id graph)
{
    static unsigned said;

    raphael_fig_session = self;
    raphael_fig_graph_ready = 0;
'''
assert old_prepare in s, 'graph_prepare anchor missing'
s = s.replace(old_prepare, new_prepare, 1)

# 3) defer first frame until graphFinish
old_ff = '''    ((void (*)(id, SEL, id, BOOL))original_fig_first_frame)(self, selector, node, timed_out);
}'''
new_ff = '''    if (self == raphael_fig_session && !raphael_fig_graph_ready) {
        raphael_pending_ff_self = self;
        raphael_pending_ff_node = node;
        raphael_pending_ff_sel = selector;
        raphael_pending_ff_timed_out = timed_out;
        say("hakios: mediaserverd: probe fig session firstFrame DEFERRED until graphFinish self=%p node=%s timedOut=%d\\n",
            self, node != NULL ? object_getClassName(node) : "(null)", timed_out);
        return;
    }
    ((void (*)(id, SEL, id, BOOL))original_fig_first_frame)(self, selector, node, timed_out);
}'''
assert s.count(old_ff) == 1, 'first_frame call anchor count %d' % s.count(old_ff)
s = s.replace(old_ff, new_ff, 1)

# 4) release deferred first frame right after graphFinish is delivered to client
old_finish = '''    ((void (*)(id, SEL, id, int))original_fig_graph_finish)(self, selector, graph, error_code);
}'''
new_finish = '''    ((void (*)(id, SEL, id, int))original_fig_graph_finish)(self, selector, graph, error_code);
    if (self == raphael_fig_session) {
        raphael_fig_graph_ready = 1;
        if (raphael_pending_ff_self != NULL) {
            id s = raphael_pending_ff_self;
            id n = raphael_pending_ff_node;
            SEL fs = raphael_pending_ff_sel;
            BOOL to = raphael_pending_ff_timed_out;
            raphael_pending_ff_self = NULL;
            raphael_pending_ff_node = NULL;
            say("hakios: mediaserverd: probe fig session firstFrame RELEASED after graphFinish self=%p node=%s timedOut=%d\\n",
                s, n != NULL ? object_getClassName(n) : "(null)", to);
            ((void (*)(id, SEL, id, BOOL))original_fig_first_frame)(s, fs, n, to);
        }
    }
}'''
assert s.count(old_finish) == 1, 'graph_finish call anchor count %d' % s.count(old_finish)
s = s.replace(old_finish, new_finish, 1)

open(p, 'w', encoding='utf-8').write(s)
print('fix_355 applied: firstFrame deferred until graphFinish')
