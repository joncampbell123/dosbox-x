
#ifdef __cplusplus
extern "C" {
#endif

extern void (*board86_reg_write)(UINT addr, REG8 data);

void board86_reset(const NP2CFG *pConfig);
void board86_bind(void);

void board86c_bind(void);

#ifdef __cplusplus
}
#endif

