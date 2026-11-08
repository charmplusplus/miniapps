#include "Headers.h"
#include <assert.h>

using std::max;
using std::min;

CProxy_Advection qtree;
CProxy_Main mainProxy;

int array_height;
int array_width;
int array_depth;

int num_chare_rows;
int num_chare_cols;
int num_chare_Zs;

int block_height;
int block_width;
int block_depth;

int min_depth, max_depth;
int max_iterations, refine_frequency;
int lb_freq;//load balancing frequency

// Stress-test options (see usage()).
enum { PLACE_HASH, PLACE_RANDOM, PLACE_ONEPE };
int place_mode = PLACE_HASH;
int hop_every = 0;
static const char *write_check = NULL, *expect_check = NULL;
static int watchdog_s = 0;

const char amrRevision[] = INQUOTES(AMR_REVISION);

float xmin, xmax, ymin, ymax, zmin, zmax;
float xctr, yctr, zctr, radius;
float dx, dy, dz, vx, vy, vz;
float apx, anx, apy, any, apz, anz;
float tmax, t, dt, cfl;
//bool inInitialMeshGenerationPhase;

float start_time, end_time;

static void usage(const char *prog) {
  CkPrintf("Usage: %s [options] max_depth block_size iterations lb_freq [array_dim]\n"
           "  -place hash|random|onepe  initial and refined block placement (default hash)\n"
           "  -hop N           every N iterations each block migrates to a pseudo-random PE\n"
           "  -write-check F   write the end-of-run mesh and solution summary to F\n"
           "  -expect-check F  abort unless the summary matches the one in F\n"
           "  -watchdog S      abort if the run has not finished after S seconds\n", prog);
  CkAbort("bad arguments");
}

static void watchdogAbort(void *, double) {
  CkAbort("amr: watchdog: the run did not finish within %d s (hang?)", watchdog_s);
}

// Ask every block for its state, then abort 3 s later.
static void watchdogExpired(void *, double) {
  CkPrintf("amr: watchdog: no end after %d s; block states follow\n", watchdog_s);
  qtree.report();
  CcdCallFnAfter(watchdogAbort, NULL, 3000.0);
}

Main::Main(CkArgMsg* m){
  ckout<<"Running amr code revision: "<<amrRevision<<endl;

  mainProxy = thisProxy;
  iterations = 0;

  // Remove the options, leaving the positional arguments in m->argv.
  int na = 1;
  for (int i = 1; i < m->argc; i++) {
    const char *a = m->argv[i];
    bool hasValue = i + 1 < m->argc;
    if (!strcmp(a, "-place") && hasValue) {
      const char *v = m->argv[++i];
      if (!strcmp(v, "hash")) place_mode = PLACE_HASH;
      else if (!strcmp(v, "random")) place_mode = PLACE_RANDOM;
      else if (!strcmp(v, "onepe")) place_mode = PLACE_ONEPE;
      else usage(m->argv[0]);
    } else if (!strcmp(a, "-hop") && hasValue) hop_every = atoi(m->argv[++i]);
    else if (!strcmp(a, "-write-check") && hasValue) write_check = m->argv[++i];
    else if (!strcmp(a, "-expect-check") && hasValue) expect_check = m->argv[++i];
    else if (!strcmp(a, "-watchdog") && hasValue) watchdog_s = atoi(m->argv[++i]);
    else if (a[0] == '-') usage(m->argv[0]);
    else m->argv[na++] = m->argv[i];
  }
  m->argc = na;

  if(m->argc < 5) usage(m->argv[0]);
  if (watchdog_s > 0) CcdCallFnAfter(watchdogExpired, NULL, watchdog_s * 1000.0);

  if (m->argc >= 6) array_height = array_width = array_depth = atoi(m->argv[5]);
  else array_height = array_width = array_depth = 128;

  block_height = block_width = block_depth = atoi(m->argv[2]);
  max_iterations = atoi(m->argv[3]);
  lb_freq = atoi(m->argv[4]);
  refine_frequency = 3;
  if(lb_freq%refine_frequency != 0){
    ckout << "load balancing frequency should be a mulitple of refine frequency(3)" << endl;
    CkExit();
  }
  if(array_width%block_width < 0 || array_width < block_width){
    ckout << "Incompatible arguments" << endl;
    CkExit();
  }

  num_chare_rows = num_chare_cols = num_chare_Zs = array_height/block_height;

  /******** Do Some Initialization *********/
  xmin = 0;
  xmax = 1;
  ymin = 0;
  ymax = 1;
  zmin = 0;
  zmax = 1;
  t = 0;
  tmax = 10000;
  cfl = 0.4;
  vx = 0.0;
  vy = 0.0;
  vz = 0.1;
  //inInitialMeshGenerationPhase = true;

  // XXX: Why don't we initialize dx/dy/dz?
  dx = (xmax - xmin)/float(array_width);
  dy = (ymax - ymin)/float(array_height);
  dz = (zmax - zmin)/float(array_depth);

  xctr = 0.5;
  yctr = 0.5;
  zctr = 0.5;

  radius = 0.2;

  apx = max(vx, (float)0.0);
  anx = min(vx, (float)0.0);
  apy = max(vy, (float)0.0);
  any = min(vy, (float)0.0);
  apz = max(vz, (float)0.0);
  anz = min(vz, (float)0.0);

  /*****End Initialization **********/
  CProxy_AdvMap map = CProxy_AdvMap::ckNew();
  CkArrayOptions opts;
  opts.setMap(map);
  qtree = CProxy_Advection::ckNew(opts);

  //save the total number of worker chares we have in this simulation
  num_chares = num_chare_rows*num_chare_cols*num_chare_Zs;
  float fdepth = (log(num_chares)/log(NUM_CHILDREN));
  int depth = (fabs(fdepth - ceil(fdepth)) < 0.000001)?ceil(fdepth):floor(fdepth);
  min_depth = depth;
  //CkAssert(min_depth >= 4);

  // To maintain the semantics of "max_depth" that set it relative to
  // a grid fo 256, offset by 4
  // XXX: Revisit this logic
  max_depth = atoi(m->argv[1]);// + min_depth - 4;
  // Magic assert
  assert((max_depth < 11) && "Depth too high for bitvector index");

  dt = min(min(dx,dy),dz)/sqrt(vx*vx+vy*vy+vz*vz) * cfl;
  dt /= pow(2., max_depth - min_depth);
  if ((t + dt) >= tmax )
    dt = tmax - t;
  t = t+dt;
    
  printf("dx: %f, apx: %f, anx: %f, dt: %f, t: %f\n", dx, apx, anx, dt, t);

  CkPrintf("Running Advection on %d processors with (%d,%d,%d) elements, minDepth = %d, maxDepth = %d, blockSize = %d, maxIter = %d\n",
           CkNumPes(), array_width, array_height, array_width, min_depth, max_depth, block_height, max_iterations);

  for (int i = 0; i < num_chare_rows; ++i)
    for (int j = 0; j < num_chare_cols; ++j)
      for (int k = 0; k < num_chare_Zs; ++k)
        qtree[OctIndex(i, j, k, min_depth)].insert(xmin, xmax, ymin, ymax, zmin, zmax);

  qtree.doneInserting();

  CkStartQD(CkCallback(CkIndex_Main::startMeshGeneration(), thisProxy));
  ppc = CProxy_AdvectionGroup::ckNew();

}

void Main::startMeshGeneration() {
  start_time = CkWallTimer();
  qtree.iterate();
}

void Main::terminate(){
  ckout << "simulation time: " << CkWallTimer() - start_time << " s" << endl;
  qtree.reportMesh();
}

// The leaves must tile the domain exactly once, and the tree must be whole:
// each refinement turns one leaf into an interior node with 8 leaf children.
void Main::meshReport(int n, double *v) {
  leaves = v[0];
  interior = v[1];
  double roots = num_chares;
  double volume = roots * pow(8.0, max_depth - min_depth);
  char summary[512];
  int len = snprintf(summary, sizeof(summary),
                     "leaves %.0f interior %.0f mass %.12e moments %.12e %.12e %.12e depths",
                     v[0], v[1], v[3], v[4], v[5], v[6]);
  for (int d = 0; d < 11; d++)
    len += snprintf(summary + len, sizeof(summary) - len, " %.0f", v[7 + d]);
  CkPrintf("amr check: %s\n", summary);

  if (v[2] != volume)
    CkAbort("amr check: the leaves cover %.0f of %.0f volume units", v[2], volume);
  if (leaves != roots + 7 * interior)
    CkAbort("amr check: %.0f leaves and %.0f interior blocks do not form %d octrees",
            leaves, interior, num_chares);

  if (write_check) {
    FILE *f = fopen(write_check, "w");
    if (!f) CkAbort("amr check: cannot write %s", write_check);
    fprintf(f, "%s\n", summary);
    fclose(f);
  }
  if (expect_check) {
    FILE *f = fopen(expect_check, "r");
    if (!f) CkAbort("amr check: cannot read %s", expect_check);
    double e[18];
    int got = fscanf(f, "leaves %lf interior %lf mass %lf moments %lf %lf %lf depths",
                     &e[0], &e[1], &e[3], &e[4], &e[5], &e[6]);
    for (int d = 0; d < 11 && got == 6 + d; d++) got += fscanf(f, "%lf", &e[7 + d]);
    fclose(f);
    if (got != 17) CkAbort("amr check: %s is not a summary", expect_check);
    for (int d = 0; d < 11; d++)
      if (e[7 + d] != v[7 + d]) CkAbort("amr check: depth %d has %.0f leaves, expected %.0f", d, v[7 + d], e[7 + d]);
    if (e[0] != v[0] || e[1] != v[1]) CkAbort("amr check: the mesh differs from %s", expect_check);
    for (int i = 3; i <= 6; i++)
      if (fabs(v[i] - e[i]) > 1e-9 * fabs(e[i]))
        CkAbort("amr check: solution summary %d is %.12e, expected %.12e", i, v[i], e[i]);
    CkPrintf("amr check: matches %s\n", expect_check);
  }
  ppc.reportCounts();
}

// Every block inserted and not destroyed must still exist, once.
void Main::countReport(int n, double *v) {
  double expected = num_chares + v[0] - v[1];
  CkPrintf("amr check: %.0f blocks inserted by refinement, %.0f destroyed by coarsening\n", v[0], v[1]);
  if (leaves + interior != expected)
    CkAbort("amr check: %.0f blocks exist, expected %.0f", leaves + interior, expected);
  CkPrintf("amr check: passed\n");
  ppc.reduceWorkUnits();
}

void Main::totalWorkUnits(int total) {
  CkPrintf("total work units = %d\n", total);
  nresponses = 0;
  ppc.reduceQdTimes();
}

#define GOLDEN_RATIO_PRIME_64 0x9e37fffffffc0001ULL

struct AdvMap : public CBase_AdvMap {
  int bits;
  AdvMap() : bits(log2(CkNumPes())) { }
  
  void pup(PUP::er &p){ bits = log2(CkNumPes()); }
  AdvMap(CkMigrateMessage *m): CBase_AdvMap(m),bits(log2(CkNumPes())){}

  int procNum(int arrayHdl, const CkArrayIndex& i) {
    int numPes = CkNumPes();
    const OctIndex& idx = *reinterpret_cast<const OctIndex*>(i.data());
    if (place_mode == PLACE_ONEPE) return numPes - 1;
    if (place_mode == PLACE_RANDOM) {
      // A child usually lands on a different PE from its parent.
      unsigned long long h = (((unsigned long long)idx.bitVector << 8) | idx.nbits) * GOLDEN_RATIO_PRIME_64;
      return int((h >> 29) % numPes);
    }
    int baseBits = 8;

    unsigned long long val = idx.bitVector >> (sizeof(unsigned int)*8 - baseBits);
    unsigned long long hash = GOLDEN_RATIO_PRIME_64 * val;

    int basePE = hash >> (64 - bits);

    unsigned long validBits = idx.bitVector & ((1L << 24) - 1);
    validBits += (1L << 22);
    unsigned long offset = validBits >> (sizeof(unsigned int)*8 - idx.nbits);
    offset += (idx.nbits == 8);

    int pe = (basePE + offset - 1) % numPes;

    return pe;
  }
};

#include "Main.def.h"
