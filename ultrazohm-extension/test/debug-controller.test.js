const {test}=require('node:test');
const assert=require('node:assert/strict');
const fs=require('node:fs');
const path=require('node:path');
const vm=require('node:vm');
function setup(portInUse=async()=>true) {
 const events={},configs=[],messages=[],factories={},tasks=[],clock={ms:0},disposable={dispose(){}};
 let id=0;
 const state={failCore:undefined,frame:'main()',missingTools:false};
 const vscode={debug:{
  registerDebugAdapterDescriptorFactory:(name,factory)=>{factories[name]=factory;return disposable;},
  onDidStartDebugSession:fn=>{events.start=fn;return disposable;},onDidTerminateDebugSession:fn=>{events.end=fn;return disposable;},
  startDebugging:async(scope,config)=>{
   if(config.ultrazohmCore===state.failCore)return false;
   configs.push(config);const session={id:String(++id),name:config.name,configuration:config,customRequest:async op=>op==='threads'?{threads:[{id:1}]}:{stackFrames:[{name:state.frame}]}};
   events.start(session);return true;
  }},extensions:{getExtension:()=>state.missingTools?undefined:{extensionPath:'/cpp',activate:async()=>{}}},
  window:{showInformationMessage:async text=>messages.push(text)},
  tasks:{executeTask:async task=>{if(tasks.length)throw Error('A second hardware server was started.');tasks.push({execution:task.execution,startedAtMs:clock.ms});}},
  Task:class{constructor(definition,scope,name,source,execution){Object.assign(this,{definition,name,execution});}},
  ProcessExecution:class{constructor(command,args,options){Object.assign(this,{command,args,options});}},
  TaskRevealKind:{Always:2},TaskPanelKind:{Dedicated:1},
  DebugAdapterExecutable:class{constructor(command,args,options){Object.assign(this,{command,args,options});}},
 };
 const module={exports:{}};
 vm.runInNewContext(fs.readFileSync(path.join(__dirname,'../debug-controller.js'),'utf8'),{module,require:name=>{
  if(name==='vscode')return vscode;
  if(name==='node:fs')return {existsSync:()=>true};
  if(name==='node:path')return path.posix;
  if(name==='./debug-tools')return {toolsForDebug:()=>({cores:[{id:'R5',port:3000},{id:'A53',port:3001}],server:'/vitis/hw_server'}),configuration:(core,root)=>({name:core.id,ultrazohmCore:core.id,ultrazohmRepository:root})};
  if(name==='./debug-rsp')return {processors:async()=>'',processorId:()=>1};
  if(name==='./service')return {portInUse:endpoint=>portInUse(endpoint,{tasks,clock})};
  throw Error(name);
 },process:{platform:'linux'},Date:{now:()=>clock.ms},setTimeout:(fn,ms)=>{clock.ms+=ms;setImmediate(fn);}});
 const api=module.exports.controller({subscriptions:[],extensionPath:'/extension'},()=>{});
 return {api,state,configs,messages,factories,events,tasks,clock};
}
test('both cores attach paused and use the bundled adapter proxy with the Vitis environment',async()=>{
 const s=setup();const tools=await s.api.prepare({},{});
 await s.api.attach({root:'/repo',scope:{},tools,env:{VITIS:'yes'},python:'/private/python',atMain:true});
 assert.equal(s.configs.length,2);assert(s.api.active('/repo'));assert(!s.api.active('/another'));
 assert.match(s.messages[0],/R5 and A53 are stopped/);
 const descriptor=s.factories['ultrazohm-gdb'].createDebugAdapterDescriptor({configuration:s.configs[0]});
 assert.equal(descriptor.command,'/private/python');assert.equal(descriptor.args[1],'/extension/debug-adapter.py');assert.equal(descriptor.options.env.VITIS,'yes');
 await assert.rejects(s.api.attach({root:'/repo'}),/Disconnect/);
 s.events.end({id:'1'});s.events.end({id:'2'});assert(!s.api.active());
});
test('partial attachment and wrong main handoff are reported without auto-detaching/resuming a core',async()=>{
 for(const mode of ['fail','frame']) {
  const s=setup();if(mode==='fail')s.state.failCore='A53';else s.state.frame='unexpected_function';
  const tools=await s.api.prepare({},{});
  await assert.rejects(s.api.attach({root:'/repo',tools,env:{},python:'/python',atMain:true}),/left open/);
  assert(s.api.active('/repo'));assert.equal(s.messages.length,0);
 }
});
test('missing C++ tools gives an actionable error before touching the hardware server',async()=>{
 const s=setup();s.state.missingTools=true;await assert.rejects(s.api.prepare({},{}),/Install Microsoft C\/C\+\+/);assert.equal(s.configs.length,0);
});
test('attach starts its hardware server when a server without GDB ports frees port 3121',async()=>{
 // A server without GDB ports holds port 3121 for 10 s. The started server opens its GDB ports 12 s later.
 const s=setup(async(endpoint,{tasks,clock})=>endpoint.endsWith(':3121')?clock.ms<10000||tasks.length>0:tasks.length>0&&clock.ms>=tasks[0].startedAtMs+12000);
 const tools=await s.api.prepare({},{});
 await s.api.attach({root:'/repo',scope:{},tools,env:{},python:'/python'});
 assert.equal(s.tasks.length,1);assert.equal(s.tasks[0].startedAtMs,10000);
 assert.equal(s.tasks[0].execution.args[1],'/extension/debug-server.py');assert.equal(s.tasks[0].execution.args[2],'/vitis/hw_server');
 assert.equal(s.clock.ms,22000);assert.equal(s.configs.length,2);
});
test('attach names the cause when a hardware server without GDB ports keeps port 3121',async()=>{
 const s=setup(async endpoint=>endpoint.endsWith(':3121'));
 const tools=await s.api.prepare({},{});
 await assert.rejects(s.api.attach({root:'/repo',scope:{},tools,env:{},python:'/python'}),/uses a hw_server without GDB ports/);
 assert.equal(s.tasks.length,0);assert.equal(s.configs.length,0);assert.equal(s.clock.ms,15200);
});
test('attach starts one hardware server on a free port 3121 and gives it 15 s to open the GDB ports',async()=>{
 const s=setup(async()=>false);
 const tools=await s.api.prepare({},{});
 await assert.rejects(s.api.attach({root:'/repo',scope:{},tools,env:{},python:'/python'}),/GDB ports 3000\/3001 are unavailable/);
 assert.equal(s.tasks.length,1);assert.equal(s.tasks[0].startedAtMs,0);assert.equal(s.clock.ms,15200);
});
