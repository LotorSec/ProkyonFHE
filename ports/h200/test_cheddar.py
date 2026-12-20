import copy,unittest
from cheddar_trials import summarize,parse,verify_record,pct
class Check(unittest.TestCase):
    def setUp(self):
        self.lines=['C5 bootparam_35.json 32768 0 0 16 2 0 5 2']
        for j in range(2):
            for k in (0,1):
                m=(j+k)%2
                for meth in (m,1-m):
                    self.lines.append(f'R5 {j} {k} {meth} {2000+200*j} 0 16 15 14 0.000034 0.000011 0.000008 0.000043')
        self.lines.append('END5')
        self.text='\n'.join(self.lines)
        self.cfg=dict(arms=['stock','fast'],reference='stock',rounds=1,count=2,slots=32768,mode=2,offset=0,input=-1,preset='35',warm=5)
    def test_valid(self):
        d=parse(self.text)
        self.assertEqual(verify_record(d,self.cfg,0),d)
        self.assertEqual(pct([1,2],.95),1.95)
    def test_reject(self):
        s=self.text
        for bad in [s[:-1],s.replace('0.000008','0.001'),s.replace('0.000011','nan'),s.replace('16 15 14','16 14 13'),s.replace('2000','-1'),s.replace('0 0 0 2000','0 0 1 2000'),s+'\n[ FAILED ]']:
            self.assertRaises(ValueError,parse,bad)
    def test_preset(self):
        d=parse(self.text)
        for field,val in [('preset','40'),('level_in',1),('level_out',15),('slots',8192),('offset',1)]:
            self.assertRaises(ValueError,verify_record,dict(d,**{field:val}),self.cfg,0)
    def test_summary(self):
        job=dict(ok=True,arm='stock',record=parse(self.text),round=0)
        other=copy.deepcopy(job)
        other['arm']='fast'
        for r in other['record']['rows']:r[3]*=.5
        data=dict(config=self.cfg,jobs=[job,other])
        vals=summarize(data)
        self.assertEqual(len(vals),8)
        self.assertEqual(vals[-1]['paired_median_speedup'],2.)
        self.assertEqual(vals[-1]['faster_inputs'],2)
        self.assertEqual(vals[-1]['faster_key_blocks'],1)
        self.assertEqual(vals[-1]['p95_us'],1095)
        other['ok']=False
        self.assertEqual(len(summarize(data)),4)
        self.cfg['rounds']=2
        self.assertEqual(summarize(data),[])
if __name__=='__main__':unittest.main()
