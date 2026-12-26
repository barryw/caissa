10 rem the first move of a game, by the caissa core
20 if peek(56)<>32 then poke 55,0:poke 56,32:clr:rem basic ends at 8192, where the core begins
30 if peek(8224)<>67 then d=peek(186):load"core",d,1:rem then basic starts again at 10
40 b=8192:p=b+64:rem jump table, parameter block
50 for i=1 to 18:poke p+i,0:next:rem no limits, no callback, no log
60 sys b:rem init
70 poke p+8,100:rem at most 100 nodes
75 poke 792,193:rem run/stop+restore must not leave the core half-way
76 rem only if 792/793 hold the kernal's 71/254; if a cartridge moved them, set both
80 sys b+21:rem search
85 poke 792,71:rem as it was
90 if peek(p)<>0 then print"status"peek(p):end
100 f=peek(p+19):t=peek(p+20):rem from and to: 16*rank+file
110 m$=chr$(65+(f and 7))+chr$(49+int(f/16))
120 m$=m$+chr$(65+(t and 7))+chr$(49+(int(t/16) and 7))
130 s=peek(p+21)+256*peek(p+22):if s>32767 then s=s-65536
140 n=peek(p+23)+256*(peek(p+24)+256*(peek(p+25)+256*peek(p+26)))
150 print"basic plays "m$;s;n;peek(p+27)
