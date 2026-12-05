#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
import os,pathlib,subprocess,tempfile,unittest
ROOT=pathlib.Path(__file__).resolve().parents[2]
class ReleaseScriptTests(unittest.TestCase):
 def test_host_release_needs_no_plugin_shader_tools(self):
  with tempfile.TemporaryDirectory() as temporary:
   root=pathlib.Path(temporary);commands=root/'bin';commands.mkdir();prefix=root/'installed'
   for name in ('dirname','mkdir','head','awk','nproc'):(commands/name).symlink_to('/usr/bin/'+name)
   for name in ('c++','dpkg-query','ctest'):
    path=commands/name;path.write_text('#!/bin/sh\n'+('echo "install ok installed"\n' if name=='dpkg-query' else 'exit 0\n'));path.chmod(0o755)
   cmake=commands/'cmake';cmake.write_text('''#!/usr/bin/python3
import pathlib,sys
if '--version' in sys.argv:print('cmake version 3.24.0')
if '--install' in sys.argv:
 root=pathlib.Path(sys.argv[sys.argv.index('--prefix')+1])
 for name in ['MikuMikuPerch','build-info-linux.json','shaders/qt/MmdVS.glsl','shaders/qt/MmdPS.glsl','shaders/qt/ShadowVS.glsl','shaders/qt/ShadowPS.glsl','shaders/qt/BlurVS.glsl','shaders/qt/BlurPS.glsl','LICENSE','include/mmp/sdk/Avatar.hpp','lib/cmake/MikuMikuPerchSDK/MikuMikuPerchSDKConfig.cmake']:
  file=root/name;file.parent.mkdir(parents=True,exist_ok=True);file.write_text('fixture')
 (root/'res/idle').mkdir(parents=True)
''');cmake.chmod(0o755)
   environment=os.environ.copy();environment['PATH']=str(commands)
   run=subprocess.run(['/bin/bash',str(ROOT/'tools/build-release-linux.sh'),'--prefix',str(prefix),'--build-dir',str(root/'build')],env=environment,text=True,capture_output=True)
   self.assertEqual(run.returncode,0,run.stdout+run.stderr)
if __name__=='__main__':unittest.main()
