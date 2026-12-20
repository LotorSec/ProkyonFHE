"""Validate scheduling arithmetic offline, independent of CUDA and CKKS."""
import random,unittest
class Tests(unittest.TestCase):
    def test_unsigned_min(self):
        # CUDA's u32 fused add-min is defined by min((a+b) mod 2^32, c).
        M=(1<<32)-1
        rng=random.Random(1219)
        for q in [1,3,97,(1<<31)-1]+[rng.randrange(1,1<<31,2) for _ in range(3000)]:
            for v in [-q,min(0,-q+1),-1,0,q-1,rng.randrange(-q,q)]:
                u=v & M
                self.assertEqual(min((u+q)&M,u),v+q if v<0 else v)
            for res in [0,q-1,q,2*q-2,rng.randrange(0,2*q-1)]:
                self.assertEqual(min((res-q)&M,res),res-q if res>=q else res)
    def test_stride(self):
        # The 16/32-column layouts have the same input/output maps for the
        # affected 7-stage phase pair at log2(degree)=16.
        def pairs(k):
            for i in range((1<<16)//(8*16*(1<<k))):
                for t in range(8<<k):
                    seg=t>>k
                    base=(i<<k)+(t&((1<<k)-1))
                    for j in range(16):
                        yield base+(seg<<9)+(j<<12),base+(seg<<13)+(j<<9)
        a,b=dict(pairs(4)),dict(pairs(5))
        self.assertEqual(a,b)
        self.assertEqual(len(a),1<<16)
        self.assertEqual(set(a.values()),set(range(1<<16)))
        self.assertEqual(set(a),set(range(1<<16)))
    def test_giant_steps(self):
        # Every giant step receives every coefficient exactly once.
        n=256
        for g in range(1,9):
            for mode in range(4):
                direct=mode!=0 and g<=2**mode
                per=2 if g<=4 else 4
                if direct:per=2 if g<=2 else 4 if g<=4 else 8
                lanes=32 if direct or g<=2 else 16
                out=[(i//32*lanes+i%lanes,i%32//lanes*per+j)
                     for i in range(n*32//lanes) for j in range(per)
                     if i%32//lanes*per+j<g]
                self.assertEqual(len(out),n*g)
                self.assertEqual(set(out),{(i,t)for i in range(n)for t in range(g)})
    def test_tiles(self):
        for batch in (2,3,4):
            for dst in range(1,128):
                count=(dst+batch*4-1)//(batch*4)
                covered=[(i*4+t)*batch+j for i in range(count)for t in range(4)for j in range(batch)]
                self.assertEqual([x for x in covered if x<dst],list(range(dst)))
                self.assertLess(len(covered)-dst,batch*4)
if __name__=='__main__':unittest.main()
