"use strict";
const $=id=>document.getElementById(id);
let token="", entries=[], chosen=null, uploadAllowed=false, limit=0, busy=false, generation=0;
const bytes=n=>n>=1048576?(n/1048576).toFixed(1)+" MiB":n>=1024?(n/1024).toFixed(1)+" KiB":n+" B";
function message(text,error=false){$("message").textContent=text;$("message").classList.toggle("error",error);}
async function api(path,options={}){
 const headers=new Headers(options.headers||{});headers.set("Authorization","Bearer "+token);
 const result=await fetch(path,{...options,headers,cache:"no-store",credentials:"omit",redirect:"error"});
 if(!result.ok)throw Error(result.status===403?"会话无效、授权已撤销或过期":result.status===429?"服务正忙，请稍后重试":"请求未通过安全检查");
 return result;
}
function render(){
 const list=$("file-list");list.replaceChildren();
 const q=$("filter").value.toLocaleLowerCase();
 for(const item of entries.filter(e=>e.name.toLocaleLowerCase().includes(q))){
  const row=document.createElement("div");row.className="file-row";
  const icon=document.createElement("span");icon.className="file-icon";icon.textContent=item.directory?"DIR":"FILE";
  const body=document.createElement("div"),name=document.createElement("div"),meta=document.createElement("div");
  name.className="file-name";name.textContent=item.name;meta.className="file-meta";meta.textContent=item.directory?"目录":bytes(item.size);
  body.append(name,meta);row.append(icon,body);
  if(item.download){const button=document.createElement("button");button.type="button";button.className="file-button";button.textContent="下载";button.addEventListener("click",()=>download(item,button));row.append(button);}
  list.append(row);
 }
 if(!list.childElementCount){const p=document.createElement("p");p.className="muted";p.textContent="没有匹配的文件或目录。";list.append(p);}
}
async function refresh(){
 const epoch=generation;
 const r=await api("/api/files");const data=await r.json();if(epoch!==generation)return;
 entries=data.entries||[];uploadAllowed=data.upload;limit=data.limit;
 $("file-count").textContent=entries.filter(e=>!e.directory).length;$("size-limit").textContent=bytes(limit);$("upload-mode").textContent=uploadAllowed?"允许上传":"只读";
 $("expires").textContent="授权至 "+new Date(data.expires*1000).toLocaleString();$("file").disabled=!uploadAllowed;updateUpload();render();await refreshQueue(epoch);
}
async function download(item,button){
 if(busy)return;busy=true;button.disabled=true;updateUpload();
 const epoch=generation;
 try{
  const r=await api("/api/download",{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify({id:item.id})});
  const data=await r.arrayBuffer();if(epoch!==generation)return;
  if(data.byteLength!==item.size||!crypto.subtle)throw Error("文件长度或安全上下文不符合要求");
  const digest=Array.from(new Uint8Array(await crypto.subtle.digest("SHA-256",data)),b=>b.toString(16).padStart(2,"0")).join("");
  if(digest!==r.headers.get("X-Share-SHA256"))throw Error("下载摘要不匹配");
  const link=document.createElement("a"),object=URL.createObjectURL(new Blob([data],{type:"application/octet-stream"}));link.href=object;link.download=item.name.split("/").pop();document.body.append(link);link.click();link.remove();setTimeout(()=>URL.revokeObjectURL(object),1000);message("下载已校验："+item.name);
 }catch(e){message(e.message,true);}finally{busy=false;button.disabled=false;updateUpload();}
}
async function refreshQueue(epoch=generation){
 const r=await api("/api/queue");const jobs=await r.json();if(epoch!==generation)return;
 const list=$("queue-list");list.replaceChildren();$("queue-panel").hidden=!jobs.length;
 const labels={pending:"待发送",active:"运行或停止中",completed:"完成",uncertain:"结果不确定",discarded:"已放弃",unavailable:"不可用"};
 for(const job of jobs){
  const row=document.createElement("div");row.className="file-row";
  const icon=document.createElement("span");icon.className="file-icon";icon.textContent="LAN";
  const body=document.createElement("div"),name=document.createElement("div"),meta=document.createElement("div");
  name.className="file-name";name.textContent=job.id;meta.className="file-meta";meta.textContent=(labels[job.state]||"不可用")+(job.peer?" · "+job.peer:"");body.append(name,meta);row.append(icon,body);
  if(job.state==="pending"||job.state==="active"){
   const button=document.createElement("button");button.type="button";button.className="file-button";const action=job.state==="pending"?"start":"stop";button.textContent=action==="start"?"启动":"停止";button.addEventListener("click",()=>queueAction(action,job.id));row.append(button);
  }
  list.append(row);
 }
}
async function queueAction(action,id){
 if(busy)return;if(!window.confirm((action==="start"?"启动":"停止")+"已批准的 LAN 任务？"))return;
 busy=true;updateUpload();const epoch=generation;
 try{await api("/api/queue/"+action,{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify({id})});await refreshQueue(epoch);if(epoch===generation)message("任务请求已受理。请刷新查看实际状态。");}catch(e){message(e.message,true);}finally{busy=false;updateUpload();}
}
$("queue-refresh").addEventListener("click",async()=>{if(busy)return;busy=true;try{await refreshQueue();}catch(e){message(e.message,true);}finally{busy=false;updateUpload();}});
function updateUpload(){$("upload").disabled=busy||!uploadAllowed||!chosen||chosen.size>limit;}
function choose(file){chosen=file||null;$("selection").textContent=chosen?chosen.name+" · "+bytes(chosen.size):"单个文件 · 32 MiB 以内";updateUpload();}
async function upload(){
 if(busy||!uploadAllowed||!chosen||chosen.size>limit)return;
 busy=true;updateUpload();const file=chosen,epoch=generation;
 try{if(!crypto.subtle)throw Error("需要本地安全上下文以校验文件");const digest=Array.from(new Uint8Array(await crypto.subtle.digest("SHA-256",await file.arrayBuffer())),b=>b.toString(16).padStart(2,"0")).join("");if(epoch!==generation)return;const r=await api("/api/upload",{method:"POST",headers:{"Content-Type":"application/octet-stream","X-Share-Name":encodeURIComponent(file.name),"X-Share-SHA256":digest},body:file});const receipt=await r.json();if(epoch!==generation)return;if(receipt.sha256!==digest||receipt.bytes!==file.size)throw Error("接收回执校验失败");$("receipt").textContent="已接收："+receipt.name+" · "+bytes(receipt.bytes)+" · SHA-256 "+receipt.sha256;choose(null);$("file").value="";message("上传完成。");}catch(e){message(e.message,true);}finally{busy=false;updateUpload();}
}
$("connect").addEventListener("click",async()=>{
 if(busy)return;const candidate=$("token").value.trim();if(!/^[0-9]{8}$/.test(candidate)){message("请输入完整的 8 位连接码。",true);return;}
 busy=true;$("connect").disabled=true;token="";$("token").value="";generation++;
 try{const result=await fetch("/api/session",{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify({code:candidate}),cache:"no-store",credentials:"omit",redirect:"error"});if(!result.ok)throw Error("连接码错误、已使用或过期，请从本机重新开启网页服务。");const session=await result.json();if(!/^[0-9a-f]{64}$/.test(session.token))throw Error("会话响应无效");token=session.token;await refresh();$("login").hidden=true;$("dashboard").hidden=false;$("connection").textContent="已连接";$("connection").classList.add("connected");message("已连接本地共享会话。");}catch(e){token="";message(e.message,true);}finally{busy=false;$("connect").disabled=false;updateUpload();}
});
$("disconnect").addEventListener("click",()=>{generation++;token="";entries=[];choose(null);uploadAllowed=false;$("file").value="";$("receipt").textContent="";$("dashboard").hidden=true;$("login").hidden=false;$("connection").textContent="未连接";$("connection").classList.remove("connected");message("本页会话已断开；重新连接需在本机停止并开启网页服务以获取新码。");});
$("refresh").addEventListener("click",async()=>{if(busy)return;busy=true;updateUpload();try{await refresh();message("清单已刷新。");}catch(e){message(e.message,true);}finally{busy=false;updateUpload();}});
$("filter").addEventListener("input",render);$("file").addEventListener("change",()=>choose($("file").files[0]));$("upload").addEventListener("click",upload);
$("drop").addEventListener("dragover",e=>{e.preventDefault();if(uploadAllowed)$("drop").classList.add("drag");});$("drop").addEventListener("dragleave",()=>$("drop").classList.remove("drag"));$("drop").addEventListener("drop",e=>{e.preventDefault();$("drop").classList.remove("drag");if(uploadAllowed&&e.dataTransfer.files.length===1)choose(e.dataTransfer.files[0]);});
let theme=0;const themes=["","light","dark"],labels=["自动","浅色","深色"];$("theme").addEventListener("click",()=>{theme=(theme+1)%3;if(themes[theme])document.documentElement.dataset.theme=themes[theme];else delete document.documentElement.dataset.theme;$("theme").textContent="主题 · "+labels[theme];});
