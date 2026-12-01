// Start latency-panel.py on the shared desktop before launching this browser.
const {chromium} = require('playwright-core');
const fs = require('node:fs');

async function measureMotion() {
    const video=document.getElementById('webrtc-video'), overlay=document.getElementById('rk-updates');
    let last, started, changes=0, advances=0, rejects=0;
    const deadline=performance.now()+35000;
    return new Promise((resolve,reject)=>{
        const timeout=setTimeout(()=>reject(Error('Timed out waiting for the full-screen frame counter')),35000);
        async function sample(_,meta) {
            try {
                if (!overlay.hidden || !video.videoWidth) { video.requestVideoFrameCallback(sample); return; }
                const x=(video.videoWidth/2)&~1, y=(video.videoHeight*.49)&~1;
                const width=Math.ceil(video.videoWidth/15/2)*2;
                const rect={x,y,width,height:2};
                const frame=new VideoFrame(video,{timestamp:Math.round(meta.mediaTime*1e6)});
                let bytes, planes;
                try {
                    if (!['I420','I420A','NV12','I444','I422'].includes(frame.format))
                        throw Error('Motion verification requires a readable YUV video frame');
                    bytes=new Uint8Array(frame.allocationSize({rect}));
                    planes=await frame.copyTo(bytes,{rect});
                } finally { frame.close(); }
                const level=slot=>bytes[planes[0].offset+Math.floor((slot+.5)*video.videoWidth/120)];
                if (level(0)<90 && level(1)>165) {
                    let id=0;
                    for(let bit=0;bit<6;++bit) id|=(level(bit+2)>125?1:0)<<bit;
                    if(started===undefined) started=performance.now();
                    if(last!==undefined && last!==id) {
                        const step=(id-last+64)%64;
                        if(step<=15) { ++changes; advances+=step; } else ++rejects;
                    }
                    last=id;
                } else if(started!==undefined) ++rejects;
                const seconds=(performance.now()-started)/1000;
                if(seconds>=5) {
                    clearTimeout(timeout);
                    resolve({seconds,distinctFrames:changes,visibleFps:changes/seconds,
                        sourceFps:advances/seconds,invalidMarkers:rejects});
                } else if(performance.now()<deadline) video.requestVideoFrameCallback(sample);
            } catch(error) { clearTimeout(timeout);reject(error); }
        }
        video.requestVideoFrameCallback(sample);
    });
}

async function checkCanvasRecovery(page) {
    const overlay = page.locator('#rk-updates');
    const viewport = page.viewportSize();
    const clip = {x: Math.floor(viewport.width / 2) - 160, y: Math.floor(viewport.height / 2) - 90,
        width: 320, height: 180};
    async function visiblePixels() {
        const png = await page.screenshot({clip});
        return page.evaluate(async encoded => {
            const img = new Image();
            img.src = 'data:image/png;base64,' + encoded;
            await img.decode();
            const canvas = document.createElement('canvas');
            canvas.width = 32;
            canvas.height = 18;
            const ctx = canvas.getContext('2d');
            ctx.drawImage(img, 0, 0, 32, 18);
            const {data} = ctx.getImageData(0, 0, 32, 18);
            let count = 0;
            for (let i = 0; i < data.length; i += 4)
                if (Math.max(data[i], data[i+1], data[i+2]) > 25) ++count;
            return count;
        }, png.toString('base64'));
    }
    await overlay.waitFor({state: 'visible'});
    const baseline = await visiblePixels();
    if (baseline < 64) throw Error('复测前请让桌面中心显示一块明亮的静止区域');
    const frames = await page.locator('#webrtc-video').evaluate(v => v.getVideoPlaybackQuality().totalVideoFrames);
    await overlay.dispatchEvent('contextlost');
    await overlay.waitFor({state: 'hidden'});
    await page.waitForFunction(n => {
        const v = document.getElementById('webrtc-video');
        return !v.paused && v.getVideoPlaybackQuality().totalVideoFrames > n + 1;
    }, frames);
    const video = await visiblePixels();
    await overlay.dispatchEvent('contextrestored');
    await overlay.waitFor({state: 'visible'});
    const restored = await visiblePixels();
    if (Math.min(video, restored) < baseline / 2) throw Error('切换时网页桌面变黑');
    return {baseline, video, restored};
}

async function run() {
    const [url, user, passwordFile] = process.argv.slice(2);
    if (!url || !user || !passwordFile || !process.env.CHROMIUM)
        throw Error('Set CHROMIUM and pass the desktop URL, web username and password file.');
    if (process.env.DIRECT === '1') {
        const host=new URL(url).hostname;
        const bypass=new Set([...(process.env.no_proxy||'').split(','),...(process.env.NO_PROXY||'').split(','),host]);
        bypass.delete('');
        process.env.no_proxy=process.env.NO_PROXY=[...bypass].join(',');
    }
    const browser = await chromium.launch({executablePath: process.env.CHROMIUM});
    try {
        const page = await browser.newPage({viewport:{width:1920,height:1080},
            ignoreHTTPSErrors:process.env.TEST_SELF_SIGNED === '1'});
        await page.goto(url);
        await page.locator('#username').fill(user);
        await page.locator('#password').fill(fs.readFileSync(passwordFile,'utf8').trim());
        await page.locator('#login-btn').click();
        if (process.env.RECOVERY === '1') {
            console.log(JSON.stringify(await checkCanvasRecovery(page)));
            return;
        }
        if(process.env.MOTION==='1') {
            await page.waitForFunction(()=>document.getElementById('webrtc-video')?.srcObject);
            const motion=await page.evaluate(measureMotion);
            console.log(JSON.stringify(motion));
            if(motion.invalidMarkers) process.exitCode=1;
            return;
        }
        await page.waitForFunction(() => document.querySelector('#rk-updates')?.hidden === false);
        const points = await page.evaluate(() => {
            const canvas = document.getElementById('rk-updates');
            const ctx = canvas.getContext('2d');
            // Find the green calibration panel in a small copy of the actual desktop.
            const preview = document.createElement('canvas');
            preview.width = 320;
            preview.height = 180;
            const p = preview.getContext('2d', {willReadFrequently:true});
            p.drawImage(canvas,0,0,320,180);
            const rgb = p.getImageData(0,0,320,180).data;
            const rows = [];
            for (let y=0; y<180; ++y) {
                let left=320, right=-1, count=0;
                for (let x=0; x<320; ++x) {
                    const i=(320*y+x)*4;
                    if (rgb[i]<40 && Math.abs(rgb[i+1]-186)<25 && Math.abs(rgb[i+2]-148)<18) {
                        left=Math.min(left,x);
                        right=x;
                        ++count;
                    }
                }
                if (count>26 && right-left>=65 && right-left<=95) rows.push({y,left,right});
            }
            if (rows.length<20) throw Error('Keep the 480×230 test window fully visible at 1080p.');
            const x0=Math.min(...rows.map(r=>r.left))/320, x1=(1+Math.max(...rows.map(r=>r.right)))/320;
            const y0=rows[0].y/180, y1=(1+rows.at(-1).y)/180;
            const rect=canvas.getBoundingClientRect();
            const centerX=Math.floor((x0+x1)*canvas.width/2), centerY=Math.floor((y0+y1)*canvas.height/2);
            const points=Array.from({length:8},(_,i)=>({
                x:Math.round(rect.left+rect.width*(x0+(x1-x0)*(i+.5)/8)),
                y:Math.round(rect.top+rect.height*(y0+(y1-y0)*.77))
            }));
            window.observed=null;
            window.targetIndex=-1;
            let started, resolveSample;
            window.awaitSample = () => {
                if (window.observed !== null) return Promise.resolve(window.observed);
                return new Promise(resolve => {
                    const timer=setTimeout(() => { resolveSample=undefined; resolve(null); },1000);
                    resolveSample = value => { clearTimeout(timer); resolveSample=undefined; resolve(value); };
                });
            };
            window.armSample = index => {
                started = undefined;
                window.observed = null;
                window.targetIndex = index;
            };
            function start(e) {
                if (e.type==='pointerrawupdate' && e.pointerType!=='mouse') return;
                const point=points[window.targetIndex];
                if (started===undefined && point && Math.abs(point.x-e.clientX)<2 && Math.abs(point.y-e.clientY)<2)
                    started=performance.now();
            }
            document.addEventListener('pointerrawupdate',start,true);
            document.addEventListener('mousemove',e=>{
                if(window.sweep && e.buttons===1) ++window.sweep.inputEvents;
                start(e);
            },true);
            function sample() {
                if (started !== undefined || window.sweep) {
                    let pixel;
                    if (!canvas.hidden) {
                        pixel=ctx.getImageData(centerX,centerY,1,1).data;
                    } else {
                        const video=document.getElementById('webrtc-video');
                        if (video.readyState<2 || video.paused) { requestAnimationFrame(sample); return; }
                        p.drawImage(video, centerX*video.videoWidth/canvas.width,
                            centerY*video.videoHeight/canvas.height, 1,1,0,0,1,1);
                        pixel=p.getImageData(0,0,1,1).data;
                    }
                    if (window.sweep) {
                        const shade=Math.round((pixel[0]-32)/26);
                        if (shade>=0 && shade<=7 && Math.abs(pixel[0]-32-26*shade)<10 &&
                            Math.abs(pixel[0]-pixel[1])<10 && shade!==window.sweep.last) {
                            if(window.sweep.last!==undefined) ++window.sweep.changes;
                            window.sweep.last=shade;
                        }
                    }
                    if (started !== undefined && Math.abs(pixel[0]-(32+26*window.targetIndex))<=9 && Math.abs(pixel[0]-pixel[1])<=9) {
                        window.observed=performance.now()-started;
                        started=undefined;
                        resolveSample?.(window.observed);
                    }
                }
                requestAnimationFrame(sample);
            }
            requestAnimationFrame(sample);
            return points;
        });
        await page.mouse.move(points[0].x,points[0].y);
        await page.waitForTimeout(400);
        if (process.env.SWEEP==='1') {
            await page.mouse.down();
            const session=await page.context().newCDPSession(page);
            await page.evaluate(()=>{window.sweep={changes:0,inputEvents:0,start:performance.now()};});
            const start=performance.now(), pending=new Set();
            let sent=0;
            for (let slot=0;slot<300;++slot) {
                const delay=start+slot*1000/60-performance.now();
                if(delay>0) await new Promise(resolve=>setTimeout(resolve,delay));
                if(pending.size>=8) continue;
                const target=points[(++sent*3)%8];
                const delivery=session.send('Input.dispatchMouseEvent',
                    {type:'mouseMoved',x:target.x,y:target.y,buttons:1,pointerType:'mouse'});
                pending.add(delivery);
                delivery.then(()=>pending.delete(delivery),()=>pending.delete(delivery));
            }
            await Promise.all(pending);
            await session.detach();
            const sweep=await page.evaluate(()=>{
                const {start,changes,inputEvents}=window.sweep;
                window.sweep=null;
                const seconds=(performance.now()-start)/1000;
                return {seconds,browserInputEvents:inputEvents,distinctUpdates:changes,visibleFps:changes/seconds};
            });
            await page.mouse.up();
            console.log(JSON.stringify({...sweep,sent,inputFps:sent/sweep.seconds}));
            return;
        }
        if (process.env.DRAG === '1') await page.mouse.down();
        const times=[];
        let previous=0, misses=0;
        const count=Number(process.env.SAMPLES || 100);
        for (let i=0;i<count;++i) {
            const next=(previous+1+Math.floor(Math.random()*7))%8;
            await page.evaluate(n=>window.armSample(n),next);
            await page.mouse.move(points[next].x,points[next].y);
            const elapsed = await page.evaluate(()=>window.awaitSample());
            if (elapsed === null) ++misses;
            else times.push(elapsed);
            previous=next;
            await page.waitForTimeout(40+Math.floor(Math.random()*25));
        }
        if (process.env.DRAG === '1') await page.mouse.up();
        times.sort((a,b)=>a-b);
        const percentile=q=>times[Math.max(0,Math.ceil(times.length*q)-1)];
        console.log(JSON.stringify({attempts:count,matched:times.length,misses,
            below50ms:times.filter(t=>t<50).length,p50:percentile(.5),p95:percentile(.95),max:times.at(-1)}));
        if (misses) process.exitCode=1;
    } finally { await browser.close(); }
}
run().catch(error=>{ console.error(error.message);process.exitCode=1; });
