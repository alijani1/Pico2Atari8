extern void vcs_Init(void);
extern void vcs_Start(char * filename);
extern void vcs_Stop(void);
extern void vcs_Step(void);
extern void vcs_Input(int key);

/* Cart bank-scheme detection — exposed so the cart screen can display
   the detected scheme before actually starting the emulator. */
extern int  detect_bank_type(unsigned char *rom, int size);
extern const char *bank_type_name(int bank);
/* Map a Stella-style Cart.Type string ("F8", "F6SC", "E7", ...) to the
   internal bank code. Returns -1 if the string doesn't map. */
extern int  bank_type_code(const char *name);

/* Optional overrides — set BEFORE vcs_Start() so the emulator skips
   its own auto-detection and uses these values. Pass -1/0 to leave
   the field on its default. Overrides self-clear after vcs_Start
   consumes them, so each launch specifies what it knows. */
extern void vcs_ClearOverrides(void);
extern void vcs_ForceBank(int bank_code);           /* -1 = no override */
extern void vcs_ForceControllers(int lcon, int rcon); /* 0 = no override */
extern void vcs_ForceSwapPaddles(int swap);          /* DB SwapPaddles flag */
extern void vcs_ForceSwapPorts(int swap);            /* DB SwapPorts flag */
extern int  vcs_portsSwapped(void);                  /* running game swaps P1/P2 */
extern void vcs_setKeypad(int pad, int keys);        /* keypad key bits, see do_keypad */

/* Effective controller for the running game — set by vcs_Start,
   consumable by emuapi to know when to swap fire-button semantics
   (paddle fire lives on the L/R joystick lines, not the JOY_BTN pin).
   Returns 0/STICK/PADDLE/KEYPAD as per resource.h. */
extern int vcs_leftController(void);
extern int vcs_rightController(void);

/* Nonzero when the running game's human player is on paddle 1 (Stella
   SwapPaddles): emuapi then routes the on-board A/B buttons to paddle
   1's fire line instead of paddle 0's. Real paddles are never swapped. */
extern int vcs_paddlesSwapped(void);




