import unittest
import buckets

def assert_backward(test, table):
    for index, (kind, words) in enumerate(table.nodes):
        if kind == 0:
            for ref in words[2:]:
                if ref & 3 == 3 and ref >> 2 >= 3:
                    test.assertLess((ref >> 2) - 3, index)

class OrderingTests(unittest.TestCase):
    def test_appended_shared_child_and_root(self):
        t = buckets.Table(4, 0, [], [])
        t.root = t.new_list([])
        child = t.new_dict({'value': t.imm(42)})
        t.append(t.root, [child, child])
        original = [(k, list(w)) for k, w in t.nodes]
        p = buckets.Table.parse(t.serialize())
        assert_backward(self, p)
        refs = p.array(p.root)
        self.assertEqual(refs[0], refs[1])
        self.assertEqual(p.integer(p.get(refs[0], 'value')), 42)
        self.assertEqual(t.nodes, original)
        self.assertEqual(p.serialize(), t.serialize())

    def test_node_keys_resorted_after_remapping(self):
        t = buckets.Table(4, 0, [], [])
        parent = t.new_list([])
        keys = [t.guid('%032X' % i) for i in range(1, 20)]
        t.append(parent, [keys[-1]])
        t.root = t.new_dict_refs([(parent, t.imm(7))] + [(k, t.imm(i)) for i, k in enumerate(keys)])
        p = buckets.Table.parse(t.serialize())
        assert_backward(self, p)
        pairs = p.items(p.root)
        self.assertEqual([k for k, _ in pairs], sorted(k for k, _ in pairs))
        self.assertEqual(sorted(p.integer(v) for _, v in pairs), sorted([7] + list(range(19))))

    def test_cycles_rejected(self):
        t = buckets.Table(4, 0, [], [])
        t.root = t.new_list([])
        t.append(t.root, [t.root])
        with self.assertRaisesRegex(ValueError, 'cyclic'):
            t.serialize()

    def test_missing_node_rejected(self):
        t = buckets.Table(4, 0, [], [])
        t.root = t.new_list([t.node_ref(500)])
        with self.assertRaisesRegex(ValueError, 'out of range'):
            t.serialize()

if __name__ == '__main__':
    unittest.main()
