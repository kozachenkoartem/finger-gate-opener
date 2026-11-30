import fs from 'node:fs';
import vm from 'node:vm';
import assert from 'node:assert/strict';

const html = fs.readFileSync(process.argv[2], 'utf8');
const script = html.match(/<script>([\s\S]*?)<\/script>/)[1];
const elements = new Map();
const element = id => {
    if (!elements.has(id)) elements.set(id, {hidden:false, disabled:false, textContent:'', value:'', elements:{enabled:{checked:false},contact:{value:'nc'}}, querySelector:()=>({disabled:false})});
    return elements.get(id);
};
let status = {
    state:'connected', message:'Previous Wi-Fi remains connected', ssid:'old', sta_ip:'10.0.0.2',
    ap_active:false, ap_ip:'', hostname:'finger-gate-test', last_trial:'',
    network_command:{id:7,result:'busy'},
};
const context = vm.createContext({
    document:{getElementById:element}, setTimeout:()=>1, clearTimeout:()=>{},
    fetch:async path=>({ok:path!=='/api/session', status:path==='/api/session'?401:200,
        json:async()=>path==='/api/session'?{error:'Sign in'}:path==='/api/hub/token'?{token:'new-token-once'}:status}),
    console,
});
vm.runInContext(script, context);
await new Promise(resolve=>setImmediate(resolve));
element('message').textContent = 'New Wi-Fi trial queued';
await vm.runInContext('pendingWifiCommand=7; refresh()', context);
assert.equal(element('otaSection').hidden, false, 'OTA is available on ordinary STA without maintenance');
assert.match(element('message').textContent, /not started.*busy/i,
    'Owner rejection after HTTP 202 must not leave the UI claiming a queued trial');

status = {...status, network_command:{id:8,result:'queued'}};
element('message').textContent = 'Waiting for network task';
await vm.runInContext('pendingWifiCommand=8; refresh()', context);
assert.equal(element('message').textContent, 'Waiting for network task', 'A queued receipt is not terminal success or failure');
console.log('Network command UI admission/rejection: PASS');

await vm.runInContext("issueHubToken('create')", context);
assert.equal(element('hubToken').value, 'new-token-once', 'only an explicit create action displays the newly issued token');
await vm.runInContext('showLogin()', context);
assert.equal(element('hubToken').value, '', 'a previously issued token is removed rather than rendered in a later session');
console.log('Hub token one-time display: PASS');

status = {...status, door:{ready:true, enabled:false, contact:'nc', state:'closed', storage_failure:false,
    event_failures:0, command:{id:12,result:'queued'}, command_receipts:[], oldest_retained_command_id:0, command_boot_id:44}};
element('doorSensor').elements.enabled.checked = true;
element('doorSensor').elements.contact.value = 'no';
await vm.runInContext('pendingDoorCommand=12; pendingDoorBoot=44; doorDirty=true; refresh()', context);
assert.equal(element('doorSensor').elements.enabled.checked, true, 'door polling preserves a pending edited enabled value');
assert.equal(element('doorSensor').elements.contact.value, 'no', 'door polling preserves a pending edited contact value');

status = {...status, door:{...status.door, enabled:true, contact:'no', command:null,
    command_receipts:[{id:12,result:'ok'}], oldest_retained_command_id:12}};
await vm.runInContext('refresh()', context);
assert.match(element('message').textContent, /Contact settings applied/, 'terminal door receipt is reported to the administrator');
assert.match(element('doorStatus').textContent, /sensor ready.*storage available/i,
    'door storage failure and sensor readiness are reported independently');
console.log('Door command UI lifecycle: PASS');

status = {...status, events:[
    {id:'1:10',event_code:0x0203,reason_code:4,type:6,result:3,source:1,source_name:'admin',elapsed_ms:2500,timestamp_ms:null},
    {id:'1:11',event_code:0x8001,reason_code:0,type:0,result:0,source:0,source_name:'fingerprint',slot:0,elapsed_ms:1,timestamp_ms:1700000000000,name:'<img src=x>'},
    {id:'1:12',event_code:65000,reason_code:0,type:200,result:200,source:255,source_name:'unknown',elapsed_ms:1,timestamp_ms:null},
]};
await vm.runInContext('refreshAudit()', context);
assert.match(element('auditLog').textContent, /размер.*образа/i, 'OTA size mismatch is described accurately');
assert.match(element('auditLog').textContent, /с момента запуска/i, 'unknown UTC is identified as uptime');
assert.match(element('auditLog').textContent, /2023-11-14.*Z/, 'known time is shown in UTC');
assert.match(element('auditLog').textContent, /<img src=x>/, 'untrusted names remain plain text');
assert.match(element('auditLog').textContent, /Слот: 0/, 'valid fingerprint slot zero is displayed');
assert.match(element('auditLog').textContent, /65000/, 'unknown event codes remain visible');

let xhr;
context.XMLHttpRequest = class {
    constructor(){xhr=this;this.upload={};this.headers={};}
    open(method,path){this.method=method;this.path=path;}
    setRequestHeader(name,value){this.headers[name]=value;}
    send(body){this.body=body;}
};
const firmware = {name:'release.bin',size:4096};
element('otaFile').files = [firmware];
vm.runInContext("csrf='test-csrf'", context);
element('otaUpload').onsubmit({preventDefault(){},target:element('otaUpload')});
assert.equal(xhr.method, 'POST');
assert.equal(xhr.path, '/api/ota/upload');
assert.equal(xhr.headers['Content-Type'], 'application/octet-stream');
assert.equal(xhr.headers['X-CSRF-Token'], 'test-csrf');
assert.equal(xhr.body, firmware, 'raw firmware file is sent without JSON or multipart wrapping');
xhr.status = 202;
xhr.onload();
assert.match(element('message').textContent, /not confirmed until startup validation/i);
assert.match(element('otaProgress').textContent, /restart/i, 'upload outcome is visible beside the firmware form');
element('otaUpload').onsubmit({preventDefault(){},target:element('otaUpload')});
xhr.status = 400;
xhr.responseText = JSON.stringify({error:'Firmware validation or preparation failed'});
xhr.onload();
assert.match(element('otaProgress').textContent, /firmware validation/i, 'validation errors replace the progress message beside the form');
element('otaUpload').onsubmit({preventDefault(){},target:element('otaUpload')});
xhr.onerror();
assert.match(element('otaProgress').textContent, /connection lost/i, 'connection loss is visible beside the firmware form');
console.log('OTA UI raw upload: PASS');
