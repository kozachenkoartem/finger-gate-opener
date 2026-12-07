import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';

const source = fs.readFileSync(new URL('../web/finger_gate_extension.js', import.meta.url), 'utf8');
const nodes = new Map();
class Element {
  constructor(id) { this.id=id;this.textContent='';this.value='';this.children=[];this.hidden=false;this.disabled=false;this.elements={}; }
  append(...children) { this.children.push(...children); }
  replaceChildren(...children) { this.children=children; }
  contains() { return false; }
  setAttribute() {}
  set innerHTML(value) {
    assert.ok(!value.includes('<img'), 'project template contains no injected value');
    for (const match of value.matchAll(/\bid="([^"]+)"/g)) nodes.set(match[1],new Element(match[1]));
    nodes.get('fgMqtt').hidden=value.includes('id="fgMqtt" hidden');
    nodes.get('fgPulse').elements.milliseconds = new Element('milliseconds');
    nodes.get('fgDoor').elements.enabled = {checked:false};
    nodes.get('fgDoor').elements.contact = {value:'nc'};
    nodes.get('fgNtp').elements.server = new Element('server');
    nodes.get('fgMqttForm').elements.enabled = {checked:false};
    nodes.get('fgMqttForm').elements.host = new Element('host');
    nodes.get('fgMqttForm').elements.port = new Element('port');
    nodes.get('fgMqttForm').elements.username = new Element('username');
    nodes.get('fgMqttForm').elements.password = new Element('password');
    nodes.get('fgMqttForm').elements.topic_prefix = new Element('topic_prefix');
  }
}
const document={getElementById:id=>nodes.get(id),createElement:tag=>new Element(tag),activeElement:null};
const malicious='<img src=x onerror=alert(1)>';
let door={ready:true,enabled:false,contact:'nc',state:'closed',command_boot_id:44,command_receipts:[],oldest_retained_command_id:0};
let ntp={server:'pool.ntp.org'};
let scheduled;
const calls=[];
const call=async(path,method,data)=>{
  calls.push({path,method,data});
  if(path==='/api/fingerprints')return {ready:true,users:[{slot:1,name:malicious,role:'User',active:true}],quarantined:[],enrollment:{active:false}};
  if(path==='/api/status')return {door};
  if(path==='/api/ntp'&&method==='GET')return ntp;
  if(path==='/api/ntp'){ntp={server:data.server};return {reboot_required:true};}
  if(path==='/api/mqtt')throw Error('MQTT is not compiled');
  if(path==='/api/door-sensor')return {command_id:12,command_boot_id:44};
  if(path==='/api/hub/token')return {token:'test-token'};
  return {};
};
const messages=[];
const context=vm.createContext({document,setTimeout:callback=>{scheduled=callback;return 1;},clearTimeout:()=>{},confirm:()=>true,console});
vm.runInContext(source,context);
const root=new Element('root');
const cleanup=context.deviceExtension(root,call,message=>messages.push(message));
await new Promise(resolve=>setImmediate(resolve));
assert.match(nodes.get('fgUsers').children[0].children[0].textContent,/^Slot 1 — <img src=x onerror=alert\(1\)>/);
assert.equal(nodes.get('fgUsers').children[0].children.length,5,'name remains text and input value');
nodes.get('fgDoor').elements.enabled.checked=true;
nodes.get('fgDoor').elements.contact.value='no';
nodes.get('fgDoor').oninput();
await nodes.get('fgDoor').onsubmit({preventDefault(){},target:nodes.get('fgDoor')});
assert.equal(nodes.get('fgDoor').elements.enabled.checked,true,'pending contact change is preserved');
assert.equal(nodes.get('fgDoor').elements.contact.value,'no','pending contact type is preserved');
door={...door,enabled:true,contact:'no',command_receipts:[{id:12,result:'ok'}],oldest_retained_command_id:12};
await scheduled();
await new Promise(resolve=>setImmediate(resolve));
assert.match(messages.at(-1),/Contact settings applied/);
assert.match(nodes.get('fgDoorStatus').textContent,/sensor ready.*storage available/);
assert.equal(nodes.get('fgNtp').elements.server.value,'pool.ntp.org','NTP form loads the saved server');
assert.equal(nodes.get('fgMqtt').hidden,true,'MQTT controls are hidden without the MQTT build endpoint');
nodes.get('fgNtp').elements.server.value='time.example';
await nodes.get('fgNtp').onsubmit({preventDefault(){},target:nodes.get('fgNtp')});
assert.equal(JSON.stringify(calls.at(-1)),JSON.stringify({path:'/api/ntp',method:'POST',data:{server:'time.example'}}),'NTP form submits the server');
assert.match(messages.at(-1),/reboot required/i);
await nodes.get('fgHubCreate').onclick();
assert.equal(nodes.get('fgHubToken').value,'test-token');
cleanup();
assert.equal(nodes.get('fgHubToken').value,'','token cleared on logout');
const mqttCall=async(path,method,data)=>{if(path==='/api/mqtt'){calls.push({path,method,data});return {enabled:true,host:'broker.example',port:1883,username:'gate',password_configured:true,topic_prefix:'site/gate',configured:true,connected:true,last_error:'connection_lost',reconnect_count:7,delivery_errors:11,dropped:13};}return call(path,method,data);};
const mqttCleanup=context.deviceExtension(new Element('mqttRoot'),mqttCall,message=>messages.push(message));
await new Promise(resolve=>setImmediate(resolve));
assert.equal(nodes.get('fgMqtt').hidden,false,'MQTT controls are shown only when the MQTT API is available');
assert.match(nodes.get('fgMqttStatus').textContent,/connected.*connection_lost.*reconnects 7.*delivery errors 11.*drops 13/i,'MQTT runtime diagnostics are rendered without credentials');
await nodes.get('fgMqttForm').onsubmit({preventDefault(){},target:nodes.get('fgMqttForm')});
assert.equal(Object.hasOwn(calls.at(-1).data,'password'),false,'untouched MQTT password remains absent from settings update');
nodes.get('fgMqttForm').elements.password.value='';
nodes.get('fgMqttForm').elements.password.oninput();
await nodes.get('fgMqttForm').onsubmit({preventDefault(){},target:nodes.get('fgMqttForm')});
assert.equal(calls.at(-1).data.password,'','explicitly empty MQTT password clears the saved password');
mqttCleanup();
