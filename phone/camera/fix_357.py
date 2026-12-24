# fix_357: when front-as-back is active, make logical Front drive the rear sensor
p = 'src/camera_device.c'
s = open(p, 'r', encoding='utf-8').read()
if 'rear_as_front' in s:
    print('fix_357 already applied'); raise SystemExit(0)
old = '''\tstatic struct camera front_as_back;
\tconst struct camera *back_camera = &cameras[0];
\tstruct device *d;

\tif (raphael_front_as_back()) {
\t\tfront_as_back = cameras[1];
\t\tfront_as_back.name = "Back Camera";
\t\tfront_as_back.unique_id = cameras[0].unique_id;
\t\tback_camera = &front_as_back;
\t}
'''
new = '''\tstatic struct camera front_as_back, rear_as_front;
\tconst struct camera *back_camera = &cameras[0];
\tconst struct camera *front_camera = &cameras[1];
\tstruct device *d;

\tif (raphael_front_as_back()) {
\t\tfront_as_back = cameras[1];
\t\tfront_as_back.name = "Back Camera";
\t\tfront_as_back.unique_id = cameras[0].unique_id;
\t\tback_camera = &front_as_back;
\t\trear_as_front = cameras[0];
\t\trear_as_front.name = "Front Camera";
\t\trear_as_front.unique_id = cameras[1].unique_id;
\t\tfront_camera = &rear_as_front;
\t\tsay("Raphael camera swap: logical Back -> front sensor 2, logical Front -> rear sensor 1");
\t}
'''
assert old in s, 'front_as_back block not found'
s = s.replace(old, new, 1)
old2 = 'if (!rear_only && (stream[1] = stream_create(allocator, &cameras[1], port_front)) == NULL) {'
new2 = 'if (!rear_only && (stream[1] = stream_create(allocator, front_camera, port_front)) == NULL) {'
assert old2 in s, 'stream[1] line not found'
s = s.replace(old2, new2, 1)
open(p, 'w', encoding='utf-8').write(s)
print('fix_357 applied to', p)
