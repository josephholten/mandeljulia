// The message loop of the MPFR reference worker (mj_reference.js, prepended with --pre-js; see
// src/app/reference_worker.cpp). The page (src/app/reference_job.cpp) posts
//   {id, point: "z0re z0im cre cim", scale, maxIterations, bailout}
// and gets back {id, orbit: Float64Array, primaryLength, criticalOffset, criticalLength, bits,
// seconds}, the orbit transferred, not copied. One job at a time: the page cancels a job by
// terminating the worker. Jobs that arrive while the module loads wait for it.
const mjQueue = [];
let mjReady = false;

function mjCompute(job) {
  const info = ccall('mj_reference_compute', 'number',
                     ['string', 'number', 'number', 'number'],
                     [job.point, job.scale, job.maxIterations, job.bailout]);
  if (!info) {
    postMessage({id: job.id, error: 'bad reference point'});
    return;
  }
  const i = info >> 3;
  const length = HEAPF64[i];
  const at = _mj_reference_orbit() >> 3;
  const orbit = HEAPF64.slice(at, at + 2 * length);
  postMessage({id: job.id, orbit, primaryLength: HEAPF64[i + 1],
               criticalOffset: HEAPF64[i + 2], criticalLength: HEAPF64[i + 3],
               bits: HEAPF64[i + 4], seconds: HEAPF64[i + 5]}, [orbit.buffer]);
}

Module['onRuntimeInitialized'] = () => {
  mjReady = true;
  while (mjQueue.length) mjCompute(mjQueue.shift());
};

self.onmessage = (event) => {
  if (mjReady) mjCompute(event.data);
  else mjQueue.push(event.data);
};
