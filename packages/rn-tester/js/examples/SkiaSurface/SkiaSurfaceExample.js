/**
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 *
 * @flow strict-local
 * @format
 */

import * as React from 'react';
import {
  Pressable,
  StyleSheet,
  Switch,
  Text,
  TextInput,
  View,
} from 'react-native';

type Props = {fabricRenderer?: string};

export default function SkiaSurfaceExample({
  fabricRenderer,
}: Props): React.Node {
  const [count, setCount] = React.useState(0);
  const [narrow, setNarrow] = React.useState(false);
  const [embedding, setEmbedding] = React.useState(false);
  const [enabled, setEnabled] = React.useState(false);
  if (embedding) {
    return (
      <View style={styles.page}>
        <Text style={styles.sampleTitle}>Embedded native controls</Text>
        <View style={[styles.controls, enabled && styles.transformed]}>
          <TextInput
            accessibilityLabel="Enter text"
            placeholder="Enter text"
            style={styles.editor}
          />
          <Switch
            accessibilityLabel="Transform controls"
            value={enabled}
            onValueChange={setEnabled}
          />
        </View>
        <Pressable onPress={() => setEmbedding(false)} style={styles.button}>
          <Text style={styles.label}>Back</Text>
        </Pressable>
      </View>
    );
  }
  return (
    <View style={styles.page}>
      <View style={styles.panel}>
        <View style={styles.header}>
          <Text style={styles.title}>
            {fabricRenderer === 'skia' ? 'Skia' : 'Native'}
          </Text>
          <Pressable
            onPress={() => setNarrow(value => !value)}
            style={styles.toggle}>
            <Text style={styles.toggleLabel}>
              {narrow ? 'Reset width' : 'Narrow width'}
            </Text>
          </Pressable>
        </View>
        <View style={[styles.sample, narrow && styles.narrow]}>
          <View style={styles.strip}>
            <View style={styles.orange} />
            <View style={styles.blue} />
          </View>
          <Text style={styles.sampleTitle}>Text layout</Text>
          <Text style={styles.body}>
            Resize the sample to compare rounded clipping and line wrapping.
            中文和 emoji 😁 share this line.
          </Text>
        </View>
        <Pressable onPress={() => setEmbedding(true)} style={styles.toggle}>
          <Text style={styles.toggleLabel}>Show native controls</Text>
        </Pressable>
        <Pressable
          onPress={() => setCount(value => value + 1)}
          style={[styles.button, count % 2 === 1 && styles.selected]}>
          <Text style={styles.label}>Press count: {count}</Text>
        </Pressable>
      </View>
    </View>
  );
}

const styles = StyleSheet.create({
  page: {
    flex: 1,
    justifyContent: 'center',
    paddingHorizontal: 18,
    backgroundColor: '#e9edea',
  },
  controls: {
    padding: 12,
    overflow: 'hidden',
    backgroundColor: '#ffffff',
    borderRadius: 12,
  },
  transformed: {opacity: 0.6, transform: [{scale: 0.8}]},
  editor: {height: 44, borderColor: '#17605d', borderWidth: 1},
  panel: {padding: 16, backgroundColor: '#ffffff', borderRadius: 16},
  header: {
    flexDirection: 'row',
    alignItems: 'center',
    justifyContent: 'space-between',
    marginBottom: 10,
  },
  title: {fontSize: 29, color: '#1a3430'},
  toggle: {
    paddingHorizontal: 12,
    minHeight: 40,
    justifyContent: 'center',
    backgroundColor: '#e5eee8',
    borderRadius: 8,
  },
  toggleLabel: {fontSize: 14, color: '#294338'},
  sample: {
    width: '100%',
    backgroundColor: '#f3f3ea',
    paddingBottom: 10,
    borderRadius: 8,
    overflow: 'hidden',
  },
  narrow: {width: '70%'},
  strip: {
    height: 24,
    flexDirection: 'row',
    alignItems: 'center',
    justifyContent: 'space-between',
    backgroundColor: '#213e45',
    overflow: 'hidden',
  },
  orange: {
    marginLeft: -9,
    width: 65,
    height: 16,
    borderRadius: 8,
    backgroundColor: '#ffa851',
  },
  blue: {marginRight: -8, width: 68, height: 10, backgroundColor: '#80cad6'},
  sampleTitle: {
    marginHorizontal: 12,
    marginTop: 8,
    fontSize: 19,
    color: '#243731',
  },
  body: {marginHorizontal: 12, marginTop: 4, fontSize: 15, color: '#455850'},
  button: {
    marginTop: 12,
    minHeight: 44,
    paddingHorizontal: 16,
    justifyContent: 'center',
    backgroundColor: '#17605d',
    borderRadius: 8,
  },
  selected: {backgroundColor: '#613b79'},
  label: {fontSize: 17, color: '#ffffff'},
});
