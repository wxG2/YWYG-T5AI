import {convert, removeBackground} from './pattern.mjs';

let original;
let foreground;
self.onmessage = ({data: message}) => {
  if (message.image) {
    original = message.image;
    foreground = undefined;
    return;
  }
  const {id, palette, settings} = message;
  try {
    const image = settings.removeBackground && !message.preprocessed
      ? (foreground ??= removeBackground(original))
      : original;
    self.postMessage({id, matrix: convert(image, palette, settings)});
  } catch (error) {
    self.postMessage({id, error: error.message});
  }
};
