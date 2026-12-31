const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const html = fs.readFileSync(path.join(__dirname, '../site/pdp-ai.html'), 'utf8');
const begin=html.indexOf('var lastNotice=0,');
const source=html.slice(begin,html.indexOf('\ntry{var saved=JSON.parse',begin));
assert.ok(source.includes('function refreshReferralStats'));
(async ()=>{
  let now=Date.parse('2027-01-01T07:59:45Z');
  let calls=0,fail=false,hold=null;
  const output={'ai-reminder':{setAttribute(){}}, 'referral-count':{}};
  const listeners={},timers=[];
  const doc={hidden:false,addEventListener:(name,fn)=>{listeners[name]=fn;}};
  class Clock extends Date {static now(){return now;}}
  const sandbox={$:id=>output[id],api:'/pdp-ai-api',Date:Clock,Intl,document:doc,
    window:{addEventListener:(name,fn)=>{listeners[name]=fn;}},
    setInterval:(fn,ms)=>timers.push({fn,ms}),
    fetch:async(url,opts)=>{
      assert.equal(url,'/pdp-ai-api/safety');assert.equal(opts.cache,'no-store');
      calls++;
      if(hold)await hold;
      if(fail)throw Error('offline');
      const prior=Number(new Intl.DateTimeFormat('en-US',{year:'numeric',timeZone:'America/Los_Angeles'}).format(new Date(now)))-1;
      return {ok:true,json:async()=>({year:prior,count:prior===2025?null:3,tracking_started:'2026-12-31',complete_year:false})};
    }};
  const settle=()=>new Promise(r=>setImmediate(r));
  vm.runInNewContext(source,sandbox);
  await settle();
  assert.equal(calls,1);
  assert.match(output['referral-count'].textContent,/No recorded count for 2025/);
  const tick=timers.find(t=>t.ms===30000).fn;
  listeners.visibilitychange();await settle();assert.equal(calls,1);
  now+=30000;tick();await settle();assert.equal(calls,2,'Pacific midnight bypasses throttle');
  assert.match(output['referral-count'].textContent,/2026: 3 recorded/);
  assert.match(output['referral-count'].textContent,/earlier counts are unavailable/);
  now+=60000;tick();await settle();assert.equal(calls,2);
  doc.hidden=true;now+=300000;tick();await settle();assert.equal(calls,2,'hidden tabs do not poll');
  doc.hidden=false;listeners.visibilitychange();await settle();assert.equal(calls,3);
  now+=300000;fail=true;tick();await settle();assert.equal(calls,4);
  assert.match(output['referral-count'].textContent,/temporarily unavailable/);
  tick();await settle();assert.equal(calls,4,'failure retry throttled');
  fail=false;now+=300000;let release;
  hold=new Promise(r=>{release=r;});
  tick();listeners.pageshow();listeners.visibilitychange();await settle();assert.equal(calls,5,'one in flight');
  release();hold=null;await settle();assert.match(output['referral-count'].textContent,/2026: 3 recorded/);
  console.log('PASS: Pacific rollover, partial-year notice, throttle, visibility, retry, single in-flight request');
})().catch(e=>{console.error(e);process.exitCode=1;});
