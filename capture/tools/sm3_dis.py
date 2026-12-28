import struct
OPS={0:'nop',1:'mov',2:'add',3:'sub',4:'mad',5:'mul',6:'rcp',7:'rsq',8:'dp3',9:'dp4',10:'min',11:'max',12:'slt',13:'sge',14:'exp',15:'log',16:'lit',17:'dst',18:'lrp',19:'frc',20:'m4x4',21:'m4x3',22:'m3x4',23:'m3x3',24:'m3x2',25:'call',26:'callnz',27:'loop',28:'ret',29:'endloop',30:'label',31:'dcl',32:'pow',33:'crs',34:'sgn',35:'abs',36:'nrm',37:'sincos',38:'rep',39:'endrep',40:'if',41:'ifc',42:'else',43:'endif',44:'break',45:'breakc',46:'mova',47:'defb',48:'defi',66:'texld',81:'def',82:'texldl'}
RT={0:'r',1:'v',2:'c',3:'a',4:'rast',5:'attr',6:'o',7:'i',8:'oC',9:'oDepth',10:'s',14:'b',15:'aL',17:'p'}
USAGE={0:'position',1:'blendweight',2:'blendindices',3:'normal',4:'psize',5:'texcoord',6:'tangent',7:'binormal',10:'color',12:'depth'}
def reg(p):
    rt=((p>>28)&7)|((p>>8)&0x18); return '%s%d'%(RT.get(rt,'?%d'%rt),p&0x7ff)
def sw(p):
    s=(p>>16)&0xff; c='xyzw'; t=''.join(c[(s>>(2*i))&3] for i in range(4))
    return '' if t=='xyzw' else '.'+t
def mask(p):
    m=(p>>16)&0xf; return '' if m==0xf else '.'+''.join(c for i,c in enumerate('xyzw') if m&(1<<i))
def dis(code):
    toks=struct.unpack('<%dI'%(len(code)//4),code); out=[]
    i=1
    while i<len(toks):
        t=toks[i]
        if t==0xFFFF: break
        op=t&0xffff
        if op==0xFFFE: i+=1+((t>>16)&0x7fff); continue
        if toks[0]&0xff00 >= 0x200: n=(t>>24)&0xf
        elif op==81: n=5
        elif op==31: n=2
        else:  # vs_1_x has no length field: parameter tokens are the ones with bit 31 set
            n=0
            while i+1+n<len(toks) and toks[i+1+n]&0x80000000: n+=1
        ps=toks[i+1:i+1+n]
        nm=OPS.get(op,'op%d'%op)
        if op==31: out.append('dcl_%s%d %s%s'%(USAGE.get(ps[0]&0x1f,ps[0]&0x1f),(ps[0]>>16)&0xf,reg(ps[1]),mask(ps[1])))
        elif op==81: out.append('def %s %s'%(reg(ps[0]),struct.unpack('<4f',struct.pack('<4I',*ps[1:5]))))
        else:
            args=[]; j=0; first=True
            while j<len(ps):
                p=ps[j]
                if first and op not in (40,41,25,26,27,38,44,45,29,39,42,43,28,30): args.append(reg(p)+mask(p)); first=False
                else:
                    rel=bool(p&0x2000)
                    mod=(p>>24)&0xf
                    s=('-' if mod==1 else '')+reg(p)
                    if rel: s=s.replace('c','c[a0+')+']'; j+=1
                    args.append(s+sw(p)); first=False
                j+=1
            out.append(nm+' '+', '.join(args))
        i+=1+n
    return out
