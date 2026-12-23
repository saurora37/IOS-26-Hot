#!/usr/bin/env python3
p = 'src/inject_media.c'
s = open(p).read()

old = '''if (output == NULL || input == NULL) {
\t\tstatic unsigned said_nil;
\t\tif (said_nil < 12) {
\t\t\tsaid_nil++;
\t\t\tsay("hakios: mediaserverd: BWGraph connect skipped (output=%p input=%p stage=%u deferred=%d)\\n",
\t\t\t    output, input, pipelineStage, deferredAttach);
\t\t}
\t\treturn YES;
\t}'''
new = '''\t{
\t\tstatic unsigned said_conn;
\t\tif (said_conn < 160) {
\t\t\tid in_node = input != NULL ? *(id *)((char *)input + 0x38) : nil;
\t\t\tsaid_conn++;
\t\t\tsay("hakios: mediaserverd: probe connect out=%p(%s) in=%p(%s node=%p:%s) stage=%u deferred=%d caller=%#lx\\n",
\t\t\t    output, output != NULL ? object_getClassName(output) : "nil",
\t\t\t    input, input != NULL ? object_getClassName(input) : "nil",
\t\t\t    in_node, in_node != NULL ? object_getClassName(in_node) : "nil",
\t\t\t    pipelineStage, deferredAttach,
\t\t\t    (unsigned long)((uintptr_t)__builtin_return_address(0) - slide));
\t\t}
\t}
\tif (output == NULL || input == NULL) {
\t\tstatic unsigned said_nil;
\t\tif (said_nil < 12) {
\t\t\tid in_node = input != NULL ? *(id *)((char *)input + 0x38) : nil;
\t\t\tsaid_nil++;
\t\t\tsay("hakios: mediaserverd: BWGraph connect skipped (output=%p input=%p inNode=%p:%s stage=%u deferred=%d caller=%#lx)\\n",
\t\t\t    output, input, in_node, in_node != NULL ? object_getClassName(in_node) : "nil",
\t\t\t    pipelineStage, deferredAttach,
\t\t\t    (unsigned long)((uintptr_t)__builtin_return_address(0) - slide));
\t\t}
\t\treturn YES;
\t}'''
if 'probe connect out=' not in s:
    if old not in s:
        raise SystemExit('fix_348: bwgraph_connect nil anchor missing')
    s = s.replace(old, new, 1)

open(p, 'w').write(s)
print('fix_348 ok')