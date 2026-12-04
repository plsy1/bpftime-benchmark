/* DynamoRIO client: at the probe function, print DR's cached thread and process IDs and the scenario (first arg). */
#include "dr_api.h"
static app_pc probe_pc;
static void at_probe(void) {
    void *dc = dr_get_current_drcontext();
    dr_mcontext_t mc = { sizeof(mc), DR_MC_INTEGER };
    dr_get_mcontext(dc, &mc);
    dr_fprintf(STDERR, "DR scen=%d tid=%d pid=%d\n", (int)mc.xdi, (int)dr_get_thread_id(dc), (int)dr_get_process_id());
}
static dr_emit_flags_t bb(void *dc, void *tag, instrlist_t *ilist, bool for_trace, bool translating) {
    if ((app_pc)tag == probe_pc && !translating)
        dr_insert_clean_call(dc, ilist, instrlist_first_app(ilist), (void *)at_probe, false, 0);
    return DR_EMIT_DEFAULT;
}
DR_EXPORT void dr_client_main(client_id_t id, int argc, const char *argv[]) {
    unsigned long long a = 0;
    if (argc > 1) dr_sscanf(argv[1], "0x%llx", &a);
    probe_pc = (app_pc)a;
    dr_register_bb_event(bb);
}
